/*
 * Copyright 2013 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkAlphaType.h"
#include "include/core/SkBBHFactory.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/core/SkData.h"
#include "include/core/SkFlattenable.h"
#include "include/core/SkFont.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPicture.h"
#include "include/core/SkPictureRecorder.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkPoint.h"
#include "include/core/SkPoint3.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkScalar.h"
#include "include/core/SkSerialProcs.h"
#include "include/core/SkShader.h"
#include "include/core/SkSize.h"
#include "include/core/SkStream.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/core/SkTileMode.h"
#include "include/core/SkTypes.h"
#include "include/effects/SkGradient.h"
#include "include/effects/SkImageFilters.h"
#include "include/effects/SkPerlinNoiseShader.h"
#include "include/gpu/GpuTypes.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/private/SkTArray.h"
#include "include/private/SkTo.h"
#include "src/core/SkBitmapDevice.h"
#include "src/core/SkCanvasPriv.h"
#include "src/core/SkDevice.h"
#include "src/core/SkImageFilterTypes.h"
#include "src/core/SkImageFilter_Base.h"
#include "src/core/SkRectPriv.h"
#include "src/core/SkSpecialImage.h"
#include "src/effects/colorfilters/SkColorFilterBase.h"
#include "src/image/SkImage_Base.h"
#include "tests/CtsEnforcement.h"
#include "tests/Test.h"
#include "tools/EncodeUtils.h"
#include "tools/Resources.h"
#include "tools/ToolUtils.h"
#include "tools/fonts/FontToolUtils.h"

#if defined(SK_GANESH)
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrRecordingContext.h"
#include "include/gpu/ganesh/SkImageGanesh.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "src/gpu/ganesh/GrCaps.h"
#include "src/gpu/ganesh/GrRecordingContextPriv.h"
#include "src/gpu/ganesh/image/GrImageUtils.h"
#include "src/gpu/ganesh/image/SkImage_GaneshBase.h"
#include "src/gpu/ganesh/image/SkSpecialImage_Ganesh.h"
#endif

#if defined(SK_GRAPHITE)
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/Image.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "include/gpu/graphite/Surface.h"
#include "src/gpu/graphite/Image_Graphite.h"
#include "src/gpu/graphite/Surface_Graphite.h"
#include "src/gpu/graphite/Texture.h"
#include "src/gpu/graphite/TextureProxy.h"
#include "tools/graphite/GraphiteToolUtils.h"
#endif

#if defined(SK_CODEC_DECODES_PNG_WITH_RUST)
#include "include/codec/SkPngRustDecoder.h"
#else
#include "include/codec/SkPngDecoder.h"
#endif

#if defined(SK_CODEC_ENCODES_PNG_WITH_RUST)
#include "include/encode/SkPngRustEncoder.h"
#else
#include "include/encode/SkPngEncoder.h"
#endif

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

using namespace skia_private;

class SkReadBuffer;
class SkWriteBuffer;
struct GrContextOptions;

static const int kBitmapSize = 4;

namespace {

#if defined(SK_GANESH)
static constexpr GrSurfaceOrigin kTestSurfaceOrigin = kTopLeft_GrSurfaceOrigin;
#endif

class MatrixTestImageFilter : public SkImageFilter_Base {
public:
    MatrixTestImageFilter(skiatest::Reporter* reporter, const SkM44& expectedMatrix)
            : SkImageFilter_Base(nullptr, 0)
            , fReporter(reporter)
            , fExpectedMatrix(expectedMatrix) {
        // Layers have an extra pixel of padding that adjusts the coordinate space
        fExpectedMatrix.postTranslate(skif::kLayerPadding, skif::kLayerPadding);
    }

private:
    Factory getFactory() const override {
        SK_ABORT("Does not participate in serialization");
        return nullptr;
    }
    const char* getTypeName() const override { return "MatrixTestImageFilter"; }

    skif::FilterResult onFilterImage(const skif::Context& ctx) const override {
        REPORTER_ASSERT(fReporter, ctx.mapping().layerMatrix() == fExpectedMatrix);
        return ctx.source();
    }

    skif::LayerSpace<SkIRect> onGetInputLayerBounds(
            const skif::Mapping& mapping,
            const skif::LayerSpace<SkIRect>& desiredOutput,
            std::optional<skif::LayerSpace<SkIRect>> contentBounds) const override {
        return desiredOutput;
    }

    std::optional<skif::LayerSpace<SkIRect>> onGetOutputLayerBounds(
            const skif::Mapping& mapping,
            std::optional<skif::LayerSpace<SkIRect>> contentBounds) const override {
        return contentBounds;
    }

    skiatest::Reporter* fReporter;
    SkM44 fExpectedMatrix;
};

void draw_gradient_circle(SkCanvas* canvas, int width, int height) {
    SkScalar x = SkIntToScalar(width / 2);
    SkScalar y = SkIntToScalar(height / 2);
    SkScalar radius = std::min(x, y) * 0.8f;
    canvas->clear(0x00000000);
    const SkColor4f colors[] = {SkColors::kWhite, SkColors::kBlack};
    sk_sp<SkShader> shader(
        SkShaders::RadialGradient({x, y}, radius, {{colors, {}, SkTileMode::kClamp}, {}})
    );
    SkPaint paint;
    paint.setShader(shader);
    canvas->drawCircle(x, y, radius, paint);
}

SkBitmap make_gradient_circle(int width, int height) {
    SkBitmap bitmap;
    bitmap.allocN32Pixels(width, height);
    SkCanvas canvas(bitmap);
    draw_gradient_circle(&canvas, width, height);
    return bitmap;
}

class FilterList {
public:
    FilterList(const sk_sp<SkImageFilter>& input, const SkIRect* cropRect = nullptr) {
        static const SkScalar kBlurSigma = SkIntToScalar(5);

        SkPoint3 location = SkPoint3::Make(0, 0, SK_Scalar1);
        {
            sk_sp<SkColorFilter> cf(SkColorFilters::Blend(SK_ColorRED, SkBlendMode::kSrcIn));

            this->addFilter("color filter",
                    SkImageFilters::ColorFilter(std::move(cf), input, cropRect));
        }
        {
            sk_sp<SkImage> gradientImage(make_gradient_circle(64, 64).asImage());
            sk_sp<SkImageFilter> gradientSource(SkImageFilters::Image(std::move(gradientImage),
                                                                      SkFilterMode::kNearest));

            this->addFilter("displacement map",
                    SkImageFilters::DisplacementMap(SkColorChannel::kR, SkColorChannel::kB, 20.0f,
                                                    std::move(gradientSource), input, cropRect));
        }
        this->addFilter("blur", SkImageFilters::Blur(SK_Scalar1, SK_Scalar1, input, cropRect));
        this->addFilter("drop shadow", SkImageFilters::DropShadow(
                SK_Scalar1, SK_Scalar1, SK_Scalar1, SK_Scalar1, SK_ColorGREEN, input, cropRect));
        this->addFilter("diffuse lighting",
                SkImageFilters::PointLitDiffuse(location, SK_ColorGREEN, 0, 0, input, cropRect));
        this->addFilter("specular lighting",
                SkImageFilters::PointLitSpecular(location, SK_ColorGREEN, 0, 0, 0, input,
                                                   cropRect));
        {
            SkScalar kernel[9] = {
                SkIntToScalar(1), SkIntToScalar(1), SkIntToScalar(1),
                SkIntToScalar(1), SkIntToScalar(-7), SkIntToScalar(1),
                SkIntToScalar(1), SkIntToScalar(1), SkIntToScalar(1),
            };
            const SkISize kernelSize = SkISize::Make(3, 3);
            const SkScalar gain = SK_Scalar1, bias = 0;

            // This filter needs a saveLayer bc it is in repeat mode
            this->addFilter("matrix convolution",
                            SkImageFilters::MatrixConvolution(
                                    kernelSize, kernel, gain, bias, SkIPoint::Make(1, 1),
                                    SkTileMode::kRepeat, false, input, cropRect),
                            true);
        }
        this->addFilter("merge", SkImageFilters::Merge(input, input, cropRect));

        {
            sk_sp<SkShader> greenColorShader = SkShaders::Color(SK_ColorGREEN);

            SkIRect leftSideCropRect = SkIRect::MakeXYWH(0, 0, 32, 64);
            sk_sp<SkImageFilter> shaderFilterLeft(SkImageFilters::Shader(greenColorShader,
                                                                         &leftSideCropRect));
            SkIRect rightSideCropRect = SkIRect::MakeXYWH(32, 0, 32, 64);
            sk_sp<SkImageFilter> shaderFilterRight(SkImageFilters::Shader(greenColorShader,
                                                                          &rightSideCropRect));


            this->addFilter("merge with disjoint inputs", SkImageFilters::Merge(
                    std::move(shaderFilterLeft), std::move(shaderFilterRight), cropRect));
        }

        this->addFilter("offset", SkImageFilters::Offset(SK_Scalar1, SK_Scalar1, input, cropRect));
        this->addFilter("dilate", SkImageFilters::Dilate(3, 2, input, cropRect));
        this->addFilter("erode", SkImageFilters::Erode(2, 3, input, cropRect));
        this->addFilter("tile", SkImageFilters::Tile(SkRect::MakeXYWH(0, 0, 50, 50),
                                                     cropRect ? SkRect::Make(*cropRect)
                                                              : SkRect::MakeXYWH(0, 0, 100, 100),
                                                     input));

        if (!cropRect) {
            SkMatrix matrix;

            matrix.setTranslate(SK_Scalar1, SK_Scalar1);
            matrix.postRotate(SkIntToScalar(45), SK_Scalar1, SK_Scalar1);

            this->addFilter("matrix",
                    SkImageFilters::MatrixTransform(matrix,
                                                    SkSamplingOptions(SkFilterMode::kLinear),
                                                    input));
        }
        {
            sk_sp<SkImageFilter> blur(SkImageFilters::Blur(kBlurSigma, kBlurSigma, input));

            this->addFilter("blur and offset", SkImageFilters::Offset(
                    kBlurSigma, kBlurSigma, std::move(blur), cropRect));
        }
        {
            SkPictureRecorder recorder;
            SkCanvas* recordingCanvas = recorder.beginRecording(64, 64);

            SkPaint greenPaint;
            greenPaint.setColor(SK_ColorGREEN);
            recordingCanvas->drawRect(SkRect::Make(SkIRect::MakeXYWH(10, 10, 30, 20)), greenPaint);
            sk_sp<SkPicture> picture(recorder.finishRecordingAsPicture());
            sk_sp<SkImageFilter> pictureFilter(SkImageFilters::Picture(std::move(picture)));

            this->addFilter("picture and blur", SkImageFilters::Blur(
                    kBlurSigma, kBlurSigma, std::move(pictureFilter), cropRect));
        }
        {
            sk_sp<SkImageFilter> paintFilter(SkImageFilters::Shader(
                    SkShaders::MakeTurbulence(SK_Scalar1, SK_Scalar1, 1, 0)));

            this->addFilter("paint and blur", SkImageFilters::Blur(
                    kBlurSigma, kBlurSigma,  std::move(paintFilter), cropRect));
        }
        this->addFilter("blend", SkImageFilters::Blend(
                SkBlendMode::kSrc, input, input, cropRect));
    }
    int count() const { return fFilters.size(); }
    SkImageFilter* getFilter(int index) const { return fFilters[index].fFilter.get(); }
    const char* getName(int index) const { return fFilters[index].fName; }
    bool needsSaveLayer(int index) const { return fFilters[index].fNeedsSaveLayer; }
private:
    struct Filter {
        Filter() : fName(nullptr), fNeedsSaveLayer(false) {}
        Filter(const char* name, sk_sp<SkImageFilter> filter, bool needsSaveLayer)
            : fName(name)
            , fFilter(std::move(filter))
            , fNeedsSaveLayer(needsSaveLayer) {
        }
        const char*                 fName;
        sk_sp<SkImageFilter>        fFilter;
        bool                        fNeedsSaveLayer;
    };
    void addFilter(const char* name, sk_sp<SkImageFilter> filter, bool needsSaveLayer = false) {
        fFilters.push_back(Filter(name, std::move(filter), needsSaveLayer));
    }

    TArray<Filter> fFilters;
};

}  // namespace

static sk_sp<skif::Backend> make_backend_compatible_with_image(const SkSpecialImage* src) {
#if defined(SK_GANESH)
    if (src->isGaneshBacked()) {
        return skif::MakeGaneshBackend(sk_ref_sp(src->getContext()), kTestSurfaceOrigin,
                                       src->props(), src->colorType());
    }
#endif
    return skif::MakeRasterBackend(src->props(), src->colorType());
}

static skif::Context make_context(const SkIRect& out, const SkSpecialImage* src) {
    sk_sp<skif::Backend> backend = make_backend_compatible_with_image(src);


    return skif::Context{std::move(backend),
                         skif::Mapping{SkM44()},
                         skif::LayerSpace<SkIRect>{out},
                         skif::FilterResult{sk_ref_sp(src)},
                         src->getColorSpace(),
                         /*stats=*/nullptr};
}
static skif::Context make_context(int outWidth, int outHeight, const SkSpecialImage* src) {
    return make_context(SkIRect::MakeWH(outWidth, outHeight), src);
}

static sk_sp<SkImage> make_small_image() {
    auto surface(SkSurfaces::Raster(SkImageInfo::MakeN32Premul(kBitmapSize, kBitmapSize)));
    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(0x00000000);
    SkPaint darkPaint;
    darkPaint.setColor(0xFF804020);
    SkPaint lightPaint;
    lightPaint.setColor(0xFF244484);
    const int kRectSize = kBitmapSize / 4;
    static_assert(kBitmapSize % 4 == 0, "bitmap size not multiple of 4");

    for (int y = 0; y < kBitmapSize; y += kRectSize) {
        for (int x = 0; x < kBitmapSize; x += kRectSize) {
            canvas->save();
            canvas->translate(SkIntToScalar(x), SkIntToScalar(y));
            canvas->drawRect(
                    SkRect::MakeXYWH(0,         0,         kRectSize, kRectSize), darkPaint);
            canvas->drawRect(
                    SkRect::MakeXYWH(kRectSize, 0,         kRectSize, kRectSize), lightPaint);
            canvas->drawRect(
                    SkRect::MakeXYWH(0,         kRectSize, kRectSize, kRectSize), lightPaint);
            canvas->drawRect(
                    SkRect::MakeXYWH(kRectSize, kRectSize, kRectSize, kRectSize), darkPaint);
            canvas->restore();
        }
    }

    return surface->makeImageSnapshot();
}

static sk_sp<SkImageFilter> make_scale(float amount, sk_sp<SkImageFilter> input) {
    float s = amount;
    float matrix[20] = { s, 0, 0, 0, 0,
                         0, s, 0, 0, 0,
                         0, 0, s, 0, 0,
                         0, 0, 0, s, 0 };
    sk_sp<SkColorFilter> filter(SkColorFilters::Matrix(matrix));
    return SkImageFilters::ColorFilter(std::move(filter), std::move(input));
}

static sk_sp<SkImageFilter> make_grayscale(sk_sp<SkImageFilter> input,
                                           const SkIRect* cropRect) {
    float matrix[20];
    memset(matrix, 0, 20 * sizeof(float));
    matrix[0] = matrix[5] = matrix[10] = 0.2126f;
    matrix[1] = matrix[6] = matrix[11] = 0.7152f;
    matrix[2] = matrix[7] = matrix[12] = 0.0722f;
    matrix[18] = 1.0f;
    sk_sp<SkColorFilter> filter(SkColorFilters::Matrix(matrix));
    return SkImageFilters::ColorFilter(std::move(filter), std::move(input), cropRect);
}

static sk_sp<SkImageFilter> make_blue(sk_sp<SkImageFilter> input, const SkIRect* cropRect) {
    sk_sp<SkColorFilter> filter(SkColorFilters::Blend(SK_ColorBLUE, SkBlendMode::kSrcIn));
    return SkImageFilters::ColorFilter(std::move(filter), std::move(input), cropRect);
}

static sk_sp<SkDevice> make_device(GrRecordingContext* rContext, const SkImageInfo& ii) {
#if defined(SK_GANESH)
    if (rContext) {
        return rContext->priv().createDevice(skgpu::Budgeted::kNo, ii, SkBackingFit::kApprox, 1,
                                             skgpu::Mipmapped::kNo, skgpu::Protected::kNo,
                                             kTestSurfaceOrigin, {},
                                             skgpu::ganesh::Device::InitContents::kUninit);
    }
#endif
    SkBitmap bm;
    SkAssertResult(bm.tryAllocPixels(ii));
    return sk_make_sp<SkBitmapDevice>(bm, SkSurfaceProps());
}

static sk_sp<SkDevice> create_empty_device(GrRecordingContext* rContext, int widthHeight) {
    const SkImageInfo ii = SkImageInfo::Make({ widthHeight, widthHeight },
                                             kRGBA_8888_SkColorType,
                                             kPremul_SkAlphaType);
    return make_device(rContext, ii);
}

static sk_sp<SkSpecialImage> create_empty_special_image(GrRecordingContext* rContext,
                                                        int widthHeight,
                                                        SkColor4f color = SkColors::kTransparent) {
    sk_sp<SkDevice> device = create_empty_device(rContext, widthHeight);

    SkASSERT(device);

    SkPaint p;
    p.setColor4f(color, /*colorSpace=*/nullptr);
    p.setBlendMode(SkBlendMode::kSrc);
    device->drawPaint(p);
    return device->snapSpecial(SkIRect::MakeWH(widthHeight, widthHeight));
}

#if !defined(SK_GANESH)
static sk_sp<SkSpecialImage> create_empty_special_image(GrDirectContext* dContext,
                                                        int widthHeight,
                                                        SkColor4f color = SkColors::kTransparent) {
    SkASSERT(!dContext);
    return create_empty_special_image(static_cast<GrRecordingContext *>(nullptr), widthHeight, color);
}
#endif

DEF_TEST(ImageFilter, reporter) {
    {
        // Check that a color matrix filter followed by a color matrix filter
        // concatenates into a single filter.
        sk_sp<SkImageFilter> doubleBrightness(make_scale(2.0f, nullptr));
        sk_sp<SkImageFilter> halfBrightness(make_scale(0.5f, std::move(doubleBrightness)));
        REPORTER_ASSERT(reporter, nullptr == halfBrightness->getInput(0));
        SkColorFilter* cf;
        REPORTER_ASSERT(reporter, halfBrightness->asColorFilter(&cf));
        cf->unref();
    }

    {
        // Check that a color filter image filter without a crop rect can be
        // expressed as a color filter.
        sk_sp<SkImageFilter> gray(make_grayscale(nullptr, nullptr));
        REPORTER_ASSERT(reporter, true == gray->asColorFilter(nullptr));
    }

    {
        // Check that a colorfilterimage filter without a crop rect but with an input
        // that is another colorfilterimage can be expressed as a colorfilter (composed).
        sk_sp<SkImageFilter> mode(make_blue(nullptr, nullptr));
        sk_sp<SkImageFilter> gray(make_grayscale(std::move(mode), nullptr));
        REPORTER_ASSERT(reporter, true == gray->asColorFilter(nullptr));
    }

    {
        // Test that if we exceed the limit of what ComposeColorFilter can combine, we still
        // can build the DAG and won't assert if we call asColorFilter.
        sk_sp<SkImageFilter> filter(make_blue(nullptr, nullptr));
        const int kWayTooManyForComposeColorFilter = 100;
        for (int i = 0; i < kWayTooManyForComposeColorFilter; ++i) {
            filter = make_blue(filter, nullptr);
            // the first few of these will succeed, but after we hit the internal limit,
            // it will then return false.
            (void)filter->asColorFilter(nullptr);
        }
    }

    {
        // Check that a color filter image filter with a crop rect cannot
        // be expressed as a color filter.
        SkIRect cropRect = SkIRect::MakeWH(100, 100);
        sk_sp<SkImageFilter> grayWithCrop(make_grayscale(nullptr, &cropRect));
        REPORTER_ASSERT(reporter, false == grayWithCrop->asColorFilter(nullptr));
    }

    {
        // Check that two non-commutative matrices are concatenated in
        // the correct order.
        float blueToRedMatrix[20] = { 0 };
        blueToRedMatrix[2] = blueToRedMatrix[18] = 1;
        float redToGreenMatrix[20] = { 0 };
        redToGreenMatrix[5] = redToGreenMatrix[18] = 1;
        sk_sp<SkColorFilter> blueToRed(SkColorFilters::Matrix(blueToRedMatrix));
        sk_sp<SkImageFilter> filter1(SkImageFilters::ColorFilter(std::move(blueToRed), nullptr));
        sk_sp<SkColorFilter> redToGreen(SkColorFilters::Matrix(redToGreenMatrix));
        sk_sp<SkImageFilter> filter2(SkImageFilters::ColorFilter(std::move(redToGreen),
                                                                 std::move(filter1)));

        SkBitmap result;
        result.allocN32Pixels(kBitmapSize, kBitmapSize);

        SkPaint paint;
        paint.setColor(SK_ColorBLUE);
        paint.setImageFilter(std::move(filter2));
        SkCanvas canvas(result);
        canvas.clear(0x0);
        SkRect rect = SkRect::Make(SkIRect::MakeWH(kBitmapSize, kBitmapSize));
        canvas.drawRect(rect, paint);
        uint32_t pixel = *result.getAddr32(0, 0);
        // The result here should be green, since we have effectively shifted blue to green.
        REPORTER_ASSERT(reporter, pixel == SK_ColorGREEN);
    }

    {
        // Tests pass by not asserting
        sk_sp<SkImage> image(make_small_image());
        SkBitmap result;
        result.allocN32Pixels(kBitmapSize, kBitmapSize);

        {
            // This tests for :
            // 1 ) location at (0,0,1)
            SkPoint3 location = SkPoint3::Make(0, 0, SK_Scalar1);
            // 2 ) location and target at same value
            SkPoint3 target = SkPoint3::Make(location.fX, location.fY, location.fZ);
            // 3 ) large negative specular exponent value
            SkScalar specularExponent = -1000;

            sk_sp<SkImageFilter> bmSrc(SkImageFilters::Image(std::move(image), {}));
            SkPaint paint;
            paint.setImageFilter(SkImageFilters::SpotLitSpecular(
                    location, target, specularExponent, 180,
                    0xFFFFFFFF, SK_Scalar1, SK_Scalar1, SK_Scalar1,
                    std::move(bmSrc)));
            SkCanvas canvas(result);
            SkRect r = SkRect::MakeIWH(kBitmapSize, kBitmapSize);
            canvas.drawRect(r, paint);
        }
    }
}

static void test_cropRects(skiatest::Reporter* reporter, GrRecordingContext* rContext) {
    // Check that all filters offset to their absolute crop rect,
    // unaffected by the input crop rect.
    // Tests pass by not asserting.
    sk_sp<SkSpecialImage> srcImg(create_empty_special_image(rContext, 100));
    SkASSERT(srcImg);

    SkIRect inputCropRect = SkIRect::MakeXYWH(8, 13, 80, 80);
    SkIRect cropRect = SkIRect::MakeXYWH(20, 30, 60, 60);
    sk_sp<SkImageFilter> input(make_grayscale(nullptr, &inputCropRect));

    FilterList filters(input, &cropRect);

    for (int i = 0; i < filters.count(); ++i) {
        SkImageFilter* filter = filters.getFilter(i);
        SkIPoint offset;
        skif::Context ctx = make_context(100, 100, srcImg.get());
        sk_sp<SkSpecialImage> resultImg(as_IFB(filter)->filterImage(ctx)
                                                       .imageAndOffset(ctx, &offset));
        REPORTER_ASSERT(reporter, resultImg, "%s", filters.getName(i));
        REPORTER_ASSERT(reporter, offset.fX == 20 && offset.fY == 30, "%s", filters.getName(i));
    }
}

static bool special_image_to_bitmap(GrDirectContext* dContext, const SkSpecialImage* src,
                                    SkBitmap* dst) {
    sk_sp<SkImage> img = src->asImage();
    if (!img) {
        return false;
    }

    if (!dst->tryAllocN32Pixels(src->width(), src->height())) {
        return false;
    }

    return img->readPixels(dContext, dst->pixmap(), src->subset().fLeft, src->subset().fTop);
}


static sk_sp<SkSpecialImage> make_special_from_image(GrDirectContext* dContext, sk_sp<SkImage> image, SkIRect rect) {
#if defined(SK_GANESH)
    if (dContext) {
        return SkSpecialImages::MakeFromTextureImage(dContext, rect, image, SkSurfaceProps());
    }
#endif
    return SkSpecialImages::MakeFromRaster(rect, std::move(image), {});
}

static void test_negative_blur_sigma(skiatest::Reporter* reporter,
                                     GrDirectContext* dContext) {
    // Check that SkBlurImageFilter will reject a negative sigma on creation, but properly uses the
    // absolute value of the mapped sigma after CTM application.
    static const int kWidth = 32, kHeight = 32;
    static const SkScalar kBlurSigma = SkIntToScalar(5);

    sk_sp<SkImageFilter> positiveFilter(SkImageFilters::Blur(kBlurSigma, kBlurSigma, nullptr));
    sk_sp<SkImageFilter> negativeFilter(SkImageFilters::Blur(-kBlurSigma, kBlurSigma, nullptr));
    REPORTER_ASSERT(reporter, !negativeFilter);

    sk_sp<SkImage> gradient = make_gradient_circle(kWidth, kHeight).asImage();
    sk_sp<SkSpecialImage> imgSrc = make_special_from_image(dContext, gradient, SkIRect::MakeWH(kWidth, kHeight));

    SkIPoint offset;
    skif::Context ctx = make_context(32, 32, imgSrc.get());

    sk_sp<SkSpecialImage> positiveResult(
            as_IFB(positiveFilter)->filterImage(ctx).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, positiveResult);

    const SkM44 negativeScale = SkM44::Scale(-SK_Scalar1, SK_Scalar1);
    skif::Context negativeCTX = ctx.withNewMapping(skif::Mapping(negativeScale));

    sk_sp<SkSpecialImage> negativeResult(
            as_IFB(positiveFilter)->filterImage(negativeCTX).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, negativeResult);


    SkBitmap positiveResultBM;
    SkBitmap negativeResultBM;

    REPORTER_ASSERT(reporter, special_image_to_bitmap(dContext, positiveResult.get(),
                                                      &positiveResultBM));
    REPORTER_ASSERT(reporter, special_image_to_bitmap(dContext, negativeResult.get(),
                                                      &negativeResultBM));

    for (int y = 0; y < kHeight; y++) {
        int diffs = memcmp(positiveResultBM.getAddr32(0, y),
                           negativeResultBM.getAddr32(0, y),
                           positiveResultBM.rowBytes());
        REPORTER_ASSERT(reporter, !diffs);
        if (diffs) {
            break;
        }
    }
}

DEF_TEST(ImageFilterNegativeBlurSigma, reporter) {
    test_negative_blur_sigma(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterNegativeBlurSigma_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_negative_blur_sigma(reporter, ctxInfo.directContext());
}
#endif

static void test_morphology_radius_with_mirror_ctm(skiatest::Reporter* reporter,
                                                   GrDirectContext* dContext) {
    // Check that SkMorphologyImageFilter maps the radius correctly when the
    // CTM contains a mirroring transform.
    static const int kWidth = 32, kHeight = 32;
    static const int kRadius = 8;

    sk_sp<SkImageFilter> filter(SkImageFilters::Dilate(kRadius, kRadius, nullptr));

    SkBitmap bitmap;
    bitmap.allocN32Pixels(kWidth, kHeight);
    SkCanvas canvas(bitmap);
    canvas.clear(SK_ColorTRANSPARENT);
    SkPaint paint;
    paint.setColor(SK_ColorWHITE);
    canvas.drawRect(SkRect::MakeXYWH(kWidth / 4, kHeight / 4, kWidth / 2, kHeight / 2),
                    paint);
    sk_sp<SkImage> image = bitmap.asImage();
    sk_sp<SkSpecialImage> imgSrc = make_special_from_image(dContext, image, SkIRect::MakeWH(kWidth, kHeight));


    SkIPoint offset;
    skif::Context ctx = make_context(32, 32, imgSrc.get());

    sk_sp<SkSpecialImage> normalResult(
            as_IFB(filter)->filterImage(ctx).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, normalResult);

    SkM44 mirrorX = SkM44::Translate(0, 32);
    mirrorX.preScale(SK_Scalar1, -SK_Scalar1);
    skif::Context mirrorXCTX = ctx.withNewMapping(skif::Mapping(mirrorX));

    sk_sp<SkSpecialImage> mirrorXResult(
            as_IFB(filter)->filterImage(mirrorXCTX).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, mirrorXResult);

    SkM44 mirrorY = SkM44::Translate(32, 0);
    mirrorY.preScale(-SK_Scalar1, SK_Scalar1);
    skif::Context mirrorYCTX = ctx.withNewMapping(skif::Mapping(mirrorY));

    sk_sp<SkSpecialImage> mirrorYResult(
            as_IFB(filter)->filterImage(mirrorYCTX).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, mirrorYResult);

    SkBitmap normalResultBM, mirrorXResultBM, mirrorYResultBM;

    REPORTER_ASSERT(reporter, special_image_to_bitmap(dContext, normalResult.get(),
                                                      &normalResultBM));
    REPORTER_ASSERT(reporter, special_image_to_bitmap(dContext, mirrorXResult.get(),
                                                      &mirrorXResultBM));
    REPORTER_ASSERT(reporter, special_image_to_bitmap(dContext, mirrorYResult.get(),
                                                      &mirrorYResultBM));

    for (int y = 0; y < kHeight; y++) {
        int diffs = memcmp(normalResultBM.getAddr32(0, y),
                           mirrorXResultBM.getAddr32(0, y),
                           normalResultBM.rowBytes());
        REPORTER_ASSERT(reporter, !diffs);
        if (diffs) {
            break;
        }
        diffs = memcmp(normalResultBM.getAddr32(0, y),
                       mirrorYResultBM.getAddr32(0, y),
                       normalResultBM.rowBytes());
        REPORTER_ASSERT(reporter, !diffs);
        if (diffs) {
            break;
        }
    }
}

DEF_TEST(MorphologyFilterRadiusWithMirrorCTM, reporter) {
    test_morphology_radius_with_mirror_ctm(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(MorphologyFilterRadiusWithMirrorCTM_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_morphology_radius_with_mirror_ctm(reporter, ctxInfo.directContext());
}
#endif

static void test_zero_blur_sigma(skiatest::Reporter* reporter, GrDirectContext* dContext) {
    // Check that SkBlurImageFilter with a zero sigma and a non-zero srcOffset works correctly.
    SkIRect cropRect = SkIRect::MakeXYWH(5, 0, 5, 10);
    sk_sp<SkImageFilter> input(SkImageFilters::Offset(0, 0, nullptr, &cropRect));
    sk_sp<SkImageFilter> filter(SkImageFilters::Blur(0, 0, std::move(input), &cropRect));

    sk_sp<SkSpecialImage> image = create_empty_special_image(dContext, 10, SkColors::kGreen);

    SkIPoint offset;
    skif::Context ctx = make_context(32, 32, image.get());


    sk_sp<SkSpecialImage> result(as_IFB(filter)->filterImage(ctx).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, offset.fX == 5 && offset.fY == 0);
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, result->width() == 5 && result->height() == 10);

    SkBitmap resultBM;

    REPORTER_ASSERT(reporter, special_image_to_bitmap(dContext, result.get(), &resultBM));

    for (int y = 0; y < resultBM.height(); y++) {
        for (int x = 0; x < resultBM.width(); x++) {
            bool diff = *resultBM.getAddr32(x, y) != SK_ColorGREEN;
            REPORTER_ASSERT(reporter, !diff);
            if (diff) {
                break;
            }
        }
    }
}

DEF_TEST(ImageFilterZeroBlurSigma, reporter) {
    test_zero_blur_sigma(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterZeroBlurSigma_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_zero_blur_sigma(reporter, ctxInfo.directContext());
}
#endif

static SkBitmap draw_decal_blur_over_blue(skiatest::Reporter* reporter,
                                          SkSurface* surface,
                                          SkAlphaType alphaType,
                                          SkColor color) {
    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::MakeN32(32, 32, alphaType));
    bitmap.eraseColor(color);

    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorBLUE);
    SkPaint paint;
    paint.setImageFilter(SkImageFilters::Blur(
            3.f, 3.f, SkTileMode::kDecal, SkImageFilters::Image(bitmap.asImage(), {})));
    canvas->drawRect(SkRect::Make(surface->imageInfo().bounds()), paint);

    SkBitmap result;
    result.allocPixels(surface->imageInfo());
    REPORTER_ASSERT(reporter, surface->readPixels(result, 0, 0));
    return result;
}

// A kDecal blur makes an opaque image's edges transparent; drawing its result must blend them.
static void test_decal_blur_of_opaque_image(skiatest::Reporter* reporter, SkSurface* surface) {
    const SkBitmap result =
            draw_decal_blur_over_blue(reporter, surface, kOpaque_SkAlphaType, SK_ColorRED);
    for (int y = 0; y < result.height(); ++y) {
        for (int x = 0; x < result.width(); ++x) {
            const U8CPU alpha = SkColorGetA(result.getColor(x, y));
            if (alpha != 0xFF) {
                ERRORF(reporter, "pixel (%d, %d) has alpha %u, expected 255", x, y, alpha);
                return;
            }
        }
    }
}

DEF_TEST(ImageFilterDecalBlurOfOpaqueImage, reporter) {
    sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(16, 16));
    test_decal_blur_of_opaque_image(reporter, surface.get());
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterDecalBlurOfOpaqueImage_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
            ctxInfo.directContext(), skgpu::Budgeted::kNo, SkImageInfo::MakeN32Premul(16, 16));
    test_decal_blur_of_opaque_image(reporter, surface.get());
}
#endif

// Away from its edges, a kDecal blur of an unpremul image draws as the image itself.
DEF_TEST(ImageFilterDecalBlurOfUnpremulImage, reporter) {
    sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(16, 16));
    const SkBitmap result = draw_decal_blur_over_blue(
            reporter, surface.get(), kUnpremul_SkAlphaType, SkColorSetARGB(0x80, 0xFF, 0, 0));

    // (15, 15) is farther from the image's edges than the blur reaches.
    const SkColor imageOverBlue = SkColorSetRGB(0x80, 0, 0x7F);
    const SkColor interior = result.getColor(15, 15);
    REPORTER_ASSERT(reporter,
                    interior == imageOverBlue,
                    "pixel (15, 15) is 0x%08x, expected 0x%08x",
                    interior,
                    imageOverBlue);
}

// Tests that, even when an upstream filter has returned null (due to failure or clipping), a
// downstream filter that affects transparent black still does so even with a nullptr input.
static void test_fail_affects_transparent_black(skiatest::Reporter* reporter,
                                                GrDirectContext* dContext) {
    sk_sp<SkImageFilter> failFilter = SkImageFilters::Empty();
    sk_sp<SkSpecialImage> source(create_empty_special_image(dContext, 5));
    skif::Context ctx = make_context(1, 1, source.get());

    sk_sp<SkColorFilter> green(SkColorFilters::Blend(SK_ColorGREEN, SkBlendMode::kSrc));
    SkASSERT(as_CFB(green)->affectsTransparentBlack());
    sk_sp<SkImageFilter> greenFilter(SkImageFilters::ColorFilter(std::move(green),
                                                                 std::move(failFilter)));
    SkIPoint offset;
    sk_sp<SkSpecialImage> result(as_IFB(greenFilter)->filterImage(ctx)
                                                     .imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, nullptr != result.get());
    if (result) {
        SkBitmap resultBM;
        REPORTER_ASSERT(reporter, special_image_to_bitmap(dContext, result.get(), &resultBM));
        REPORTER_ASSERT(reporter, *resultBM.getAddr32(0, 0) == SK_ColorGREEN);
    }
}

DEF_TEST(ImageFilterFailAffectsTransparentBlack, reporter) {
    test_fail_affects_transparent_black(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterFailAffectsTransparentBlack_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_fail_affects_transparent_black(reporter, ctxInfo.directContext());
}
#endif

DEF_TEST(ImageFilterDrawTiled, reporter) {
    // Check that all filters when drawn tiled (with subsequent clip rects) exactly
    // match the same filters drawn with a single full-canvas bitmap draw.
    // Tests pass by not asserting.

    FilterList filters(nullptr);

    SkBitmap untiledResult, tiledResult;
    const int width = 64, height = 64;
    untiledResult.allocN32Pixels(width, height);
    tiledResult.allocN32Pixels(width, height);
    SkCanvas tiledCanvas(tiledResult);
    SkCanvas untiledCanvas(untiledResult);
    const int tileSize = 8;

    SkPaint textPaint;
    textPaint.setColor(SK_ColorWHITE);
    SkFont font(ToolUtils::DefaultPortableTypeface(), height);

    const char* text = "ABC";
    const SkScalar yPos = SkIntToScalar(height);

    for (int scale = 1; scale <= 2; ++scale) {
        for (int i = 0; i < filters.count(); ++i) {
            SkPaint combinedPaint;
            combinedPaint.setColor(SK_ColorWHITE);
            combinedPaint.setImageFilter(sk_ref_sp(filters.getFilter(i)));

            untiledCanvas.clear(SK_ColorTRANSPARENT);
            untiledCanvas.save();
            untiledCanvas.scale(SkIntToScalar(scale), SkIntToScalar(scale));
            untiledCanvas.drawString(text, 0, yPos, font, combinedPaint);
            untiledCanvas.restore();

            tiledCanvas.clear(SK_ColorTRANSPARENT);
            for (int y = 0; y < height; y += tileSize) {
                for (int x = 0; x < width; x += tileSize) {
                    tiledCanvas.save();
                    const SkRect clipRect = SkRect::MakeXYWH(x, y, tileSize, tileSize);
                    tiledCanvas.clipRect(clipRect);
                    if (filters.needsSaveLayer(i)) {
                        tiledCanvas.saveLayer(nullptr, &combinedPaint);
                            tiledCanvas.scale(SkIntToScalar(scale), SkIntToScalar(scale));
                            tiledCanvas.drawString(text, 0, yPos, font, textPaint);
                        tiledCanvas.restore();
                    } else {
                        tiledCanvas.scale(SkIntToScalar(scale), SkIntToScalar(scale));
                        tiledCanvas.drawString(text, 0, yPos, font, combinedPaint);
                    }

                    tiledCanvas.restore();
                }
            }

            if (!ToolUtils::equal_pixels(untiledResult, tiledResult)) {
                SkString encoded;
                SkString errString("Tiled image filter doesn't match untiled reference");
                errString.append("\nExpected: ");
                if (ToolUtils::BitmapToBase64DataURI(untiledResult, &encoded)) {
                    errString.append(encoded);
                } else {
                    errString.append("failed to encode");
                }

                errString.append("\nActual: ");
                if (ToolUtils::BitmapToBase64DataURI(tiledResult, &encoded)) {
                    errString.append(encoded);
                } else {
                    errString.append("failed to encode");
                }

                ERRORF(reporter, "%s\n%s", filters.getName(i), errString.c_str());
            }
        }
    }
}

static void draw_saveLayer_picture(int width, int height, int tileSize,
                                   SkBBHFactory* factory, SkBitmap* result) {

    SkMatrix matrix;
    matrix.setTranslate(SkIntToScalar(50), 0);

    sk_sp<SkColorFilter> cf(SkColorFilters::Blend(SK_ColorWHITE, SkBlendMode::kSrc));
    sk_sp<SkImageFilter> cfif(SkImageFilters::ColorFilter(std::move(cf), nullptr));
    sk_sp<SkImageFilter> imageFilter(SkImageFilters::MatrixTransform(matrix,
                                                                     SkSamplingOptions(),
                                                                     std::move(cfif)));

    SkPaint paint;
    paint.setImageFilter(std::move(imageFilter));
    SkPictureRecorder recorder;
    SkRect bounds = SkRect::Make(SkIRect::MakeXYWH(0, 0, 50, 50));
    SkCanvas* recordingCanvas = recorder.beginRecording(SkIntToScalar(width),
                                                        SkIntToScalar(height),
                                                        factory);
    recordingCanvas->translate(-55, 0);
    recordingCanvas->saveLayer(&bounds, &paint);
    recordingCanvas->restore();
    sk_sp<SkPicture> picture1(recorder.finishRecordingAsPicture());

    result->allocN32Pixels(width, height);
    SkCanvas canvas(*result);
    canvas.clear(0);
    canvas.clipRect(SkRect::Make(SkIRect::MakeWH(tileSize, tileSize)));
    canvas.drawPicture(picture1.get());
}

DEF_TEST(ImageFilterDrawMatrixBBH, reporter) {
    // Check that matrix filter when drawn tiled with BBH exactly
    // matches the same thing drawn without BBH.
    // Tests pass by not asserting.

    const int width = 200, height = 200;
    const int tileSize = 100;
    SkBitmap result1, result2;
    SkRTreeFactory factory;

    draw_saveLayer_picture(width, height, tileSize, &factory, &result1);
    draw_saveLayer_picture(width, height, tileSize, nullptr, &result2);

    for (int y = 0; y < height; y++) {
        int diffs = memcmp(result1.getAddr32(0, y), result2.getAddr32(0, y), result1.rowBytes());
        REPORTER_ASSERT(reporter, !diffs);
        if (diffs) {
            break;
        }
    }
}

static sk_sp<SkImageFilter> make_blur(sk_sp<SkImageFilter> input) {
    return SkImageFilters::Blur(SK_Scalar1, SK_Scalar1, std::move(input));
}

static sk_sp<SkImageFilter> make_drop_shadow(sk_sp<SkImageFilter> input) {
    return SkImageFilters::DropShadow(100, 100, 10, 10, SK_ColorBLUE, std::move(input));
}

DEF_TEST(ImageFilterBlurThenShadowBounds, reporter) {
    sk_sp<SkImageFilter> filter1(make_blur(nullptr));
    sk_sp<SkImageFilter> filter2(make_drop_shadow(std::move(filter1)));

    static const SkIRect kContentBounds = SkIRect::MakeXYWH(0, 0, 100, 100);

    // For output, the [0,0,100,100] source is expanded to [-3,-3,103,103] by the initial blur.
    // The drop shadow is translated by [100,100] and further outset by 30px -> [67,67,233,233],
    // The blend unions the inner blur result with the drop shadow to get [-3,-3,233,233].
    static const SkIRect kExpectedOutputBounds = SkIRect::MakeLTRB(-3, -3, 233, 233);
    SkIRect outputBounds = filter2->filterBounds(kContentBounds,
                                                 SkMatrix::I(),
                                                 SkImageFilter::kForward_MapDirection);
    REPORTER_ASSERT(reporter, outputBounds == kExpectedOutputBounds);

    // For input, it should be able to restrict itself to the source content.
    SkIRect inputBounds = filter2->filterBounds(kExpectedOutputBounds,
                                                SkMatrix::I(),
                                                SkImageFilter::kReverse_MapDirection,
                                                &kContentBounds);

    REPORTER_ASSERT(reporter, inputBounds == kContentBounds);
}

DEF_TEST(ImageFilterShadowThenBlurBounds, reporter) {
    sk_sp<SkImageFilter> filter1(make_drop_shadow(nullptr));
    sk_sp<SkImageFilter> filter2(make_blur(std::move(filter1)));

    static const SkIRect kContentBounds = SkIRect::MakeXYWH(0, 0, 100, 100);
    // For output, the [0,0,100,100] source is translated by 100px and outset by 30px for the drop
    // shadow = [70,70,230,230], then blended back with its original to get [0,0,230,230]. This is
    // then outset by 3px for the outer blur to get [-3,-3,233,233].
    static const SkIRect kExpectedOutputBounds = SkIRect::MakeLTRB(-3, -3, 233, 233);
    SkIRect outputBounds = filter2->filterBounds(kContentBounds,
                                                 SkMatrix::I(),
                                                 SkImageFilter::kForward_MapDirection);
    REPORTER_ASSERT(reporter, outputBounds == kExpectedOutputBounds);

    // For input, it should be able to restrict itself to the source content.
    SkIRect inputBounds = filter2->filterBounds(kExpectedOutputBounds,
                                                SkMatrix::I(),
                                                SkImageFilter::kReverse_MapDirection,
                                                &kContentBounds);
    REPORTER_ASSERT(reporter, inputBounds == kContentBounds);
}

DEF_TEST(ImageFilterDilateThenBlurBounds, reporter) {
    sk_sp<SkImageFilter> filter1(SkImageFilters::Dilate(2, 2, nullptr));
    sk_sp<SkImageFilter> filter2(make_drop_shadow(std::move(filter1)));

    static const SkIRect kContentBounds = SkIRect::MakeXYWH(0, 0, 100, 100);
    // For output, the [0,0,100,100] source is outset by dilate radius (2px) to [-2,-2,102,102].
    // This is then translated by 100px and outset by 30px for the drop shadow = [68,68,232,232].
    // Finally this is joined with the original dilate result to get [-2,-2,232,232].
    static const SkIRect kExpectedOutputBounds = SkIRect::MakeLTRB(-2, -2, 232, 232);
    SkIRect outputBounds = filter2->filterBounds(kContentBounds,
                                                 SkMatrix::I(),
                                                 SkImageFilter::kForward_MapDirection);
    REPORTER_ASSERT(reporter, outputBounds == kExpectedOutputBounds);

    // For input, it should be able to restrict itself to the source content.
    SkIRect inputBounds = filter2->filterBounds(kExpectedOutputBounds,
                                                SkMatrix::I(),
                                                SkImageFilter::kReverse_MapDirection,
                                                &kContentBounds);
    REPORTER_ASSERT(reporter, inputBounds == kContentBounds);
}

DEF_TEST(ImageFilterScaledBlurRadius, reporter) {
    // Each blur should spread 3*sigma, so 3 for the blur and 30 for the shadow
    // (before the CTM). Bounds should be computed correctly in the presence of
    // a (possibly negative) scale.
    sk_sp<SkImageFilter> blur(make_blur(nullptr));
    sk_sp<SkImageFilter> dropShadow(make_drop_shadow(nullptr));
    {
        // Uniform scale by 2.
        SkMatrix scaleMatrix;
        scaleMatrix.setScale(2, 2);
        static const SkIRect kBounds = SkIRect::MakeLTRB(0, 0, 200, 200);

        static const SkIRect kExpectedBlurBounds = SkIRect::MakeLTRB(-6, -6, 206, 206);
        SkIRect blurBounds = blur->filterBounds(
                kBounds, scaleMatrix, SkImageFilter::kForward_MapDirection, nullptr);
        REPORTER_ASSERT(reporter, blurBounds == kExpectedBlurBounds);
        SkIRect reverseBlurBounds = blur->filterBounds(
                kExpectedBlurBounds, scaleMatrix, SkImageFilter::kReverse_MapDirection, &kBounds);
        REPORTER_ASSERT(reporter, reverseBlurBounds == kBounds);

        static const SkIRect kExpectedShadowBounds = SkIRect::MakeLTRB(0, 0, 460, 460);
        SkIRect shadowBounds = dropShadow->filterBounds(
                kBounds, scaleMatrix, SkImageFilter::kForward_MapDirection, nullptr);
        REPORTER_ASSERT(reporter, shadowBounds == kExpectedShadowBounds);

        SkIRect reverseShadowBounds = dropShadow->filterBounds(
                kExpectedShadowBounds, scaleMatrix, SkImageFilter::kReverse_MapDirection, &kBounds);
        REPORTER_ASSERT(reporter, reverseShadowBounds == kBounds);
    }
    {
        // Vertical flip.
        SkMatrix scaleMatrix;
        scaleMatrix.setScale(1, -1);
        static const SkIRect kBounds = SkIRect::MakeLTRB(0, -100, 100, 0);

        static const SkIRect kExpectedBlurBounds = SkIRect::MakeLTRB(-3, -103, 103, 3);
        SkIRect blurBounds = blur->filterBounds(
                kBounds, scaleMatrix, SkImageFilter::kForward_MapDirection, nullptr);
        REPORTER_ASSERT(reporter, blurBounds == kExpectedBlurBounds);
        SkIRect reverseBlurBounds = blur->filterBounds(
                kExpectedBlurBounds, scaleMatrix, SkImageFilter::kReverse_MapDirection, &kBounds);
        REPORTER_ASSERT(reporter, reverseBlurBounds == kBounds);

        SkIRect kExpectedShadowBounds = SkIRect::MakeLTRB(0, -230, 230, 0);
        SkIRect shadowBounds = dropShadow->filterBounds(
                kBounds, scaleMatrix, SkImageFilter::kForward_MapDirection, nullptr);
        REPORTER_ASSERT(reporter, shadowBounds == kExpectedShadowBounds);
        SkIRect reverseShadowBounds = dropShadow->filterBounds(
                kExpectedShadowBounds, scaleMatrix, SkImageFilter::kReverse_MapDirection, &kBounds);
        REPORTER_ASSERT(reporter, reverseShadowBounds == kBounds);
    }
}

DEF_TEST(ImageFilterComposedBlurFastBounds, reporter) {
    sk_sp<SkImageFilter> filter1(make_blur(nullptr));
    sk_sp<SkImageFilter> filter2(make_blur(nullptr));
    sk_sp<SkImageFilter> composedFilter(SkImageFilters::Compose(std::move(filter1),
                                                                std::move(filter2)));

    static const SkRect kBoundsSrc = SkRect::MakeIWH(100, 100);
    static const SkRect kExpectedBounds = SkRect::MakeXYWH(-6, -6, 112, 112);
    SkRect boundsDst = composedFilter->computeFastBounds(kBoundsSrc);

    REPORTER_ASSERT(reporter, boundsDst == kExpectedBounds);
}

DEF_TEST(ImageFilterUnionBounds, reporter) {
    sk_sp<SkImageFilter> offset(SkImageFilters::Offset(50, 0, nullptr));
    // Regardless of which order they appear in, the image filter bounds should
    // be combined correctly.
    {
        sk_sp<SkImageFilter> composite(SkImageFilters::Blend(SkBlendMode::kSrcOver, offset));
        SkRect bounds = SkRect::MakeIWH(100, 100);
        // Intentionally aliasing here, as that's what the real callers do.
        bounds = composite->computeFastBounds(bounds);
        REPORTER_ASSERT(reporter, bounds == SkRect::MakeIWH(150, 100));
    }
    {
        sk_sp<SkImageFilter> composite(SkImageFilters::Blend(SkBlendMode::kSrcOver, nullptr,
                                                             offset, nullptr));
        SkRect bounds = SkRect::MakeIWH(100, 100);
        // Intentionally aliasing here, as that's what the real callers do.
        bounds = composite->computeFastBounds(bounds);
        REPORTER_ASSERT(reporter, bounds == SkRect::MakeIWH(150, 100));
    }
}

static void test_imagefilter_merge_result_size(skiatest::Reporter* reporter,
                                               GrRecordingContext* rContext) {
    SkBitmap greenBM;
    greenBM.allocN32Pixels(20, 20);
    greenBM.eraseColor(SK_ColorGREEN);
    sk_sp<SkImage> greenImage(greenBM.asImage());
    sk_sp<SkImageFilter> source(SkImageFilters::Image(std::move(greenImage), {}));
    sk_sp<SkImageFilter> merge(SkImageFilters::Merge(source, source));

    sk_sp<SkSpecialImage> srcImg(create_empty_special_image(rContext, 1));

    skif::Context ctx = make_context(100, 100, srcImg.get());
    SkIPoint offset;

    sk_sp<SkSpecialImage> resultImg(as_IFB(merge)->filterImage(ctx).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, resultImg);

    REPORTER_ASSERT(reporter, resultImg->width() == 20 && resultImg->height() == 20);
}

DEF_TEST(ImageFilterMergeResultSize, reporter) {
    test_imagefilter_merge_result_size(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMergeResultSize_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_imagefilter_merge_result_size(reporter, ctxInfo.directContext());
}
#endif

static void draw_blurred_rect(SkCanvas* canvas) {
    SkPaint filterPaint;
    filterPaint.setColor(SK_ColorWHITE);
    filterPaint.setImageFilter(SkImageFilters::Blur(SkIntToScalar(8), 0, nullptr));
    canvas->saveLayer(nullptr, &filterPaint);
    SkPaint whitePaint;
    whitePaint.setColor(SK_ColorWHITE);
    canvas->drawRect(SkRect::Make(SkIRect::MakeWH(4, 4)), whitePaint);
    canvas->restore();
}

static void draw_picture_clipped(SkCanvas* canvas, const SkRect& clipRect, const SkPicture* picture) {
    canvas->save();
    canvas->clipRect(clipRect);
    canvas->drawPicture(picture);
    canvas->restore();
}

DEF_TEST(ImageFilterDrawTiledBlurRTree, reporter) {
    // Check that the blur filter when recorded with RTree acceleration,
    // and drawn tiled (with subsequent clip rects) exactly
    // matches the same filter drawn with without RTree acceleration.
    // This tests that the "bleed" from the blur into the otherwise-blank
    // tiles is correctly rendered.
    // Tests pass by not asserting.

    int width = 16, height = 8;
    SkBitmap result1, result2;
    result1.allocN32Pixels(width, height);
    result2.allocN32Pixels(width, height);
    SkCanvas canvas1(result1);
    SkCanvas canvas2(result2);
    int tileSize = 8;

    canvas1.clear(0);
    canvas2.clear(0);

    SkRTreeFactory factory;

    SkPictureRecorder recorder1, recorder2;
    // The only difference between these two pictures is that one has RTree aceleration.
    SkCanvas* recordingCanvas1 = recorder1.beginRecording(width, height);
    SkCanvas* recordingCanvas2 = recorder2.beginRecording(width, height, &factory);

    draw_blurred_rect(recordingCanvas1);
    draw_blurred_rect(recordingCanvas2);
    sk_sp<SkPicture> picture1(recorder1.finishRecordingAsPicture());
    sk_sp<SkPicture> picture2(recorder2.finishRecordingAsPicture());
    for (int y = 0; y < height; y += tileSize) {
        for (int x = 0; x < width; x += tileSize) {
            SkRect tileRect = SkRect::Make(SkIRect::MakeXYWH(x, y, tileSize, tileSize));
            draw_picture_clipped(&canvas1, tileRect, picture1.get());
            draw_picture_clipped(&canvas2, tileRect, picture2.get());
        }
    }
    for (int y = 0; y < height; y++) {
        int diffs = memcmp(result1.getAddr32(0, y), result2.getAddr32(0, y), result1.rowBytes());
        REPORTER_ASSERT(reporter, !diffs);
        if (diffs) {
            break;
        }
    }
}

DEF_TEST(ImageFilterMatrixConvolution, reporter) {
    // Check that a 1x3 filter does not cause a spurious assert.
    SkScalar kernel[3] = {
        SkIntToScalar( 1), SkIntToScalar( 1), SkIntToScalar( 1),
    };
    SkISize kernelSize = SkISize::Make(1, 3);
    SkScalar gain = SK_Scalar1, bias = 0;
    SkIPoint kernelOffset = SkIPoint::Make(0, 0);

    sk_sp<SkImageFilter> filter(SkImageFilters::MatrixConvolution(
            kernelSize, kernel, gain, bias, kernelOffset, SkTileMode::kRepeat, false, nullptr));

    SkBitmap result;
    int width = 16, height = 16;
    result.allocN32Pixels(width, height);
    SkCanvas canvas(result);
    canvas.clear(0);

    SkPaint paint;
    paint.setImageFilter(std::move(filter));
    SkRect rect = SkRect::Make(SkIRect::MakeWH(width, height));
    canvas.drawRect(rect, paint);
}

DEF_TEST(ImageFilterMatrixConvolutionBorder, reporter) {
    // Check that a filter with borders outside the target bounds
    // does not crash.
    SkScalar kernel[3] = {
        0, 0, 0,
    };
    SkISize kernelSize = SkISize::Make(3, 1);
    SkScalar gain = SK_Scalar1, bias = 0;
    SkIPoint kernelOffset = SkIPoint::Make(2, 0);

    sk_sp<SkImageFilter> filter(SkImageFilters::MatrixConvolution(
            kernelSize, kernel, gain, bias, kernelOffset, SkTileMode::kClamp, true, nullptr));

    SkBitmap result;

    int width = 10, height = 10;
    result.allocN32Pixels(width, height);
    SkCanvas canvas(result);
    canvas.clear(0);

    SkPaint filterPaint;
    filterPaint.setImageFilter(std::move(filter));
    SkRect bounds = SkRect::MakeIWH(1, 10);
    SkRect rect = SkRect::Make(SkIRect::MakeWH(width, height));
    SkPaint rectPaint;
    canvas.saveLayer(&bounds, &filterPaint);
    canvas.drawRect(rect, rectPaint);
    canvas.restore();
}

static void test_big_kernel(skiatest::Reporter* reporter, GrRecordingContext* rContext) {
    // Check that a kernel that is too big for the GPU still works
    SkScalar identityKernel[49] = {
        0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 1, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0
    };
    SkISize kernelSize = SkISize::Make(7, 7);
    SkScalar gain = SK_Scalar1, bias = 0;
    SkIPoint kernelOffset = SkIPoint::Make(0, 0);

    sk_sp<SkImageFilter> filter(SkImageFilters::MatrixConvolution(
            kernelSize, identityKernel, gain, bias, kernelOffset,
            SkTileMode::kClamp, true, nullptr));

    sk_sp<SkSpecialImage> srcImg(create_empty_special_image(rContext, 100));
    SkASSERT(srcImg);

    SkIPoint offset;
    skif::Context ctx = make_context(100, 100, srcImg.get());
    sk_sp<SkSpecialImage> resultImg(as_IFB(filter)->filterImage(ctx).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, resultImg);
    REPORTER_ASSERT(reporter, SkToBool(rContext) == resultImg->isGaneshBacked());
    REPORTER_ASSERT(reporter, resultImg->width() == 100 && resultImg->height() == 100);
    REPORTER_ASSERT(reporter, offset.fX == 0 && offset.fY == 0);
}

DEF_TEST(ImageFilterMatrixConvolutionBigKernel, reporter) {
    test_big_kernel(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMatrixConvolutionBigKernel_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_big_kernel(reporter, ctxInfo.directContext());
}
#endif

namespace {

// b/580868051: When the layer-space coordinates of a filter DAG are near INT32_MAX, the
// MatrixConvolution's sample bounds saturate and, since float32 can't represent pixel centers at
// that magnitude, FilterResult::analyzeBounds() concluded that the child's image covered all
// sampled coordinates. The child's image was then exposed as a non-strict shader over its entire
// approx-fit backing texture and the kernel read stale texels from a recycled scratch texture.
constexpr SkColor kLeakMarkerColor = SK_ColorRED;

void seed_scratch_textures(const std::function<sk_sp<SkSurface>(int, int)>& makeSurface,
                           const std::function<void()>& flush) {
    // Fill render targets with the marker color and then release them so that their textures are
    // returned to the GPU resource cache for reuse as scratch textures by the image filter DAG.
    // Cover all of the approx-fit sizes the DAG might request.
    for (int w = 256; w <= 1024; w *= 2) {
        for (int h = 256; h <= 2048; h *= 2) {
            sk_sp<SkSurface> surface = makeSurface(w, h);
            if (surface) {
                surface->getCanvas()->clear(kLeakMarkerColor);
            }
        }
    }
    flush();
}

void test_matrix_convolution_saturated_bounds(
        skiatest::Reporter* reporter,
        const std::function<sk_sp<SkSurface>(int, int)>& makeSurface,
        const std::function<void()>& flush) {
    constexpr int kSize = 256;
    // T = 2^31 - 384 is exactly representable in float, but the convolution's kernel reach
    // (255px to the right) extends past INT32_MAX.
    constexpr float kT = 2147483264.f;

    std::array<SkScalar, 256> kernel{};
    kernel[255] = 1.f;

    sk_sp<SkImageFilter> filter = SkImageFilters::Offset(kT, 0.f, nullptr);
    filter = SkImageFilters::Blur(1.f, 0.f, SkTileMode::kDecal, std::move(filter));
    filter = SkImageFilters::MatrixConvolution({256, 1},
                                               kernel.data(),
                                               /*gain=*/1.f,
                                               /*bias=*/0.f,
                                               /*kernelOffset=*/{0, 0},
                                               SkTileMode::kDecal,
                                               /*convolveAlpha=*/true,
                                               std::move(filter));
    REPORTER_ASSERT(reporter, filter);
    filter = SkImageFilters::Offset(-kT, 0.f, std::move(filter));

    seed_scratch_textures(makeSurface, flush);

    sk_sp<SkSurface> surface = makeSurface(kSize, kSize);
    if (!surface) {
        ERRORF(reporter, "Could not create target surface");
        return;
    }
    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorTRANSPARENT);

    SkPaint paint;
    paint.setColor(SK_ColorGREEN);
    paint.setImageFilter(std::move(filter));
    canvas->drawRect(SkRect::MakeWH(2 * kSize, kSize), paint);

    SkBitmap bm;
    bm.allocPixels(SkImageInfo::Make(kSize, kSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType));
    if (!surface->readPixels(bm, 0, 0)) {
        ERRORF(reporter, "Could not read back target surface");
        return;
    }

    // The source content is only ever green (with a blurred alpha), so any pixel with a non-zero
    // red or blue channel must have come from texels that the filter DAG never wrote.
    int leakedPixels = 0;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            SkColor c = bm.getColor(x, y);
            if (SkColorGetR(c) != 0 || SkColorGetB(c) != 0) {
                ++leakedPixels;
            }
        }
    }
    REPORTER_ASSERT(reporter, leakedPixels == 0, "%d pixels sampled stale texture data",
                    leakedPixels);
}

// b/587060387: Similar to the above, but the desync comes from morphology_pass() deriving its
// intermediate pass bounds from a saturated outset, so the final pass samples beyond what the
// previous pass rendered.
void test_morphology_saturated_bounds(
        skiatest::Reporter* reporter,
        const std::function<sk_sp<SkSurface>(int, int)>& makeSurface,
        const std::function<void()>& flush) {
    constexpr int kWidth = 650;
    constexpr int kHeight = 2048;
    constexpr float kDX = 2147483008.f;
    constexpr float kDY = 67108864.f;

    sk_sp<SkImageFilter> filter = SkImageFilters::Offset(kDX, kDY, nullptr);
    // Blink crops every primitive; a huge crop rounds out to SK_MaxS32FitsInFloat in layer space.
    const SkRect hugeCrop = SkRect::MakeLTRB(-1e10f, -1e10f, 1e10f, 1e10f);
    filter = SkImageFilters::Dilate(256.f, 0.f, std::move(filter), hugeCrop);
    REPORTER_ASSERT(reporter, filter);
    filter = SkImageFilters::Offset(-kDX, -kDY, std::move(filter));

    seed_scratch_textures(makeSurface, flush);

    sk_sp<SkSurface> surface = makeSurface(kWidth, kHeight);
    if (!surface) {
        ERRORF(reporter, "Could not create target surface");
        return;
    }
    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorTRANSPARENT);
    canvas->clipIRect(SkIRect::MakeXYWH(94, 1, 543, 2045));

    // Like Blink's ctx.filter, apply the filter with a layer (drawing with the filter on the paint
    // would quick-reject the 1px rect since its fast bounds collapse at these coordinates).
    SkPaint layerPaint;
    layerPaint.setImageFilter(std::move(filter));
    canvas->saveLayer(nullptr, &layerPaint);
    SkPaint paint;
    paint.setColor(SK_ColorBLACK);
    canvas->drawRect(SkRect::MakeXYWH(94, 1, 1, 1), paint);
    canvas->restore();

    SkBitmap bm;
    bm.allocPixels(SkImageInfo::Make(kWidth, kHeight, kRGBA_8888_SkColorType,
                                     kPremul_SkAlphaType));
    if (!surface->readPixels(bm, 0, 0)) {
        ERRORF(reporter, "Could not read back target surface");
        return;
    }

    // Only black (or transparent) can be produced by dilating a black pixel.
    int leakedPixels = 0;
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            SkColor c = bm.getColor(x, y);
            if (SkColorGetR(c) != 0 || SkColorGetG(c) != 0 || SkColorGetB(c) != 0) {
                ++leakedPixels;
            }
        }
    }
    REPORTER_ASSERT(reporter, leakedPixels == 0, "%d pixels sampled stale texture data",
                    leakedPixels);
}

// b/584291467: End-to-end reproduction of the minified periodic blur leak. Both columns of the
// shear CTM have float32 length 1.0 so SkMatrix::decomposeScale() keeps the filter at 1:1 layer
// resolution (1025x1033 inside a 1536x1536 kApprox blur scratch texture), while layer->device
// minifies X by ~1/1026 so Step 3's prior device-space kRoundEpsilon inset fell inside
// safeImageBounds while true fragment centers sampled unwritten scratch columns.
void test_minified_periodic_blur_subset_clamp(
        skiatest::Reporter* reporter,
        const std::function<sk_sp<SkSurface>(int, int)>& makeSurface,
        const std::function<void()>& flush) {
    constexpr int kW = 1025;
    constexpr int kH = 1033;
    constexpr int kApproxSize = 1536; // skgpu::GetApproxSize({1025, 1033})

    // Seed two kApprox-sized render targets with red and flush so they return to the GPU resource
    // cache as reusable scratch textures.
    {
        sk_sp<SkSurface> s0 = makeSurface(kApproxSize, kApproxSize);
        sk_sp<SkSurface> s1 = makeSurface(kApproxSize, kApproxSize);
        if (s0) {
            s0->getCanvas()->clear(kLeakMarkerColor);
        }
        if (s1) {
            s1->getCanvas()->clear(kLeakMarkerColor);
        }
    }
    flush();

    SkBitmap blackBm;
    blackBm.allocPixels(SkImageInfo::Make(kW, kH, kRGBA_8888_SkColorType, kPremul_SkAlphaType));
    blackBm.eraseColor(SK_ColorBLACK);
    blackBm.setImmutable();
    sk_sp<SkImage> blackImg = SkImages::RasterFromBitmap(blackBm);
    REPORTER_ASSERT(reporter, blackImg);
    if (!blackImg) {
        return;
    }

    const SkRect srcRect = SkRect::MakeWH(kW, kH);
    sk_sp<SkImageFilter> filter =
            SkImageFilters::Image(std::move(blackImg), SkSamplingOptions(SkFilterMode::kLinear));
    filter = SkImageFilters::Crop(srcRect, SkTileMode::kRepeat, std::move(filter));
    filter = SkImageFilters::Blur(1.f, 0.f, std::move(filter));
    filter = SkImageFilters::Tile(srcRect, SkRect::MakeLTRB(-20000.f, -20000.f, 50000.f, 50000.f),
                                  std::move(filter));
    REPORTER_ASSERT(reporter, filter);

    sk_sp<SkSurface> surface = makeSurface(2, 2);
    if (!surface) {
        ERRORF(reporter, "Could not create target surface");
        return;
    }
    SkCanvas* canvas = surface->getCanvas();
    canvas->clear(SK_ColorTRANSPARENT);

    // Column 0 = (0.0009747046, -0.99999952) has float32 length 1.0; column 1 = (0, 1).
    // Fragment centers at x = 0.5 / 1.5 map to texel x = -0.476 / 1025.476 (outside [0, 1025)),
    // while 0.001-device-px-inset corners map to +0.55 / 1024.45 (inside [0.501, 1024.499]).
    const SkMatrix shear = SkMatrix::MakeAll(0.0009747046f, 0.f, 0.5004639f,
                                            -0.99999952f,   1.f, -1.5f,
                                             0.f,           0.f, 1.f);
    canvas->concat(shear);

    SkPaint layerPaint;
    layerPaint.setImageFilter(std::move(filter));
    canvas->saveLayer(nullptr, &layerPaint);
    canvas->restore();

    SkBitmap bm;
    bm.allocPixels(SkImageInfo::Make(2, 2, kRGBA_8888_SkColorType, kPremul_SkAlphaType));
    if (!surface->readPixels(bm, 0, 0)) {
        ERRORF(reporter, "Could not read back target surface");
        return;
    }

    int leakedPixels = 0;
    SkColor firstBad = 0;
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            SkColor c = bm.getColor(x, y);
            if (c != SK_ColorBLACK) {
                if (leakedPixels == 0) {
                    firstBad = c;
                }
                ++leakedPixels;
            }
        }
    }
    REPORTER_ASSERT(reporter, leakedPixels == 0,
                    "%d pixels were not opaque black (first = 0x%08x)", leakedPixels, firstBad);
}

void run_saturated_bounds_tests(
        skiatest::Reporter* reporter,
        const std::function<sk_sp<SkSurface>(int, int)>& makeSurface,
        const std::function<void()>& flush) {
    {
        skiatest::ReporterContext subtest(reporter, SkString("MatrixConvolution"));
        test_matrix_convolution_saturated_bounds(reporter, makeSurface, flush);
    }
    {
        skiatest::ReporterContext subtest(reporter, SkString("Morphology"));
        test_morphology_saturated_bounds(reporter, makeSurface, flush);
    }
    {
        skiatest::ReporterContext subtest(reporter, SkString("MinifiedPeriodicBlur"));
        test_minified_periodic_blur_subset_clamp(reporter, makeSurface, flush);
    }
}

} // anonymous namespace

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterSaturatedBounds_Ganesh,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    auto dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent()) {
        return;
    }
    auto makeSurface = [dContext](int w, int h) {
        return SkSurfaces::RenderTarget(dContext,
                                        skgpu::Budgeted::kYes,
                                        SkImageInfo::MakeN32Premul(w, h),
                                        /*sampleCount=*/1,
                                        kTestSurfaceOrigin,
                                        /*surfaceProps=*/nullptr);
    };
    auto flush = [dContext]() { dContext->flushAndSubmit(GrSyncCpu::kYes); };

    run_saturated_bounds_tests(reporter, makeSurface, flush);
}
#endif

#if defined(SK_GRAPHITE)
DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(ImageFilterSaturatedBounds_Graphite,
                                         reporter,
                                         context,
                                         CtsEnforcement::kNever) {
    if (context->supportsProtectedContent()) {
        return;
    }
    std::unique_ptr<skgpu::graphite::Recorder> recorder =
            context->makeRecorder(ToolUtils::CreateTestingRecorderOptions());
    auto makeSurface = [r = recorder.get()](int w, int h) {
        return SkSurfaces::RenderTarget(r, SkImageInfo::MakeN32Premul(w, h));
    };
    auto flush = [r = recorder.get(), context]() {
        std::unique_ptr<skgpu::graphite::Recording> recording = r->snap();
        if (recording) {
            skgpu::graphite::InsertRecordingInfo insertInfo;
            insertInfo.fRecording = recording.get();
            context->insertRecording(insertInfo);
            context->submit(skgpu::graphite::SyncToCpu::kYes);
        }
    };

    run_saturated_bounds_tests(reporter, makeSurface, flush);
}
#endif

DEF_TEST(ImageFilterCropRect, reporter) {
    test_cropRects(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterCropRect_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_cropRects(reporter, ctxInfo.directContext());
}
#endif

DEF_TEST(ImageFilterMatrix, reporter) {
    SkBitmap temp;
    temp.allocN32Pixels(100, 100);
    SkCanvas canvas(temp);
    canvas.scale(SkIntToScalar(2), SkIntToScalar(2));

    const SkM44 expectedMatrix = canvas.getLocalToDevice();

    SkRTreeFactory factory;
    SkPictureRecorder recorder;
    SkCanvas* recordingCanvas = recorder.beginRecording(100, 100, &factory);

    SkPaint paint;
    paint.setImageFilter(sk_sp<SkImageFilter>(new MatrixTestImageFilter(reporter, expectedMatrix)));
    recordingCanvas->saveLayer(nullptr, &paint);
    SkPaint solidPaint;
    solidPaint.setColor(0xFFFFFFFF);
    recordingCanvas->save();
    recordingCanvas->scale(SkIntToScalar(10), SkIntToScalar(10));
    recordingCanvas->drawRect(SkRect::Make(SkIRect::MakeWH(100, 100)), solidPaint);
    recordingCanvas->restore(); // scale
    recordingCanvas->restore(); // saveLayer

    canvas.drawPicture(recorder.finishRecordingAsPicture());
}

static void test_clipped_picture_imagefilter(skiatest::Reporter* reporter,
                                             GrRecordingContext* rContext) {
    sk_sp<SkPicture> picture;

    {
        SkRTreeFactory factory;
        SkPictureRecorder recorder;
        SkCanvas* recordingCanvas = recorder.beginRecording(1, 1, &factory);

        // Create an SkPicture which simply draws a green 1x1 rectangle.
        SkPaint greenPaint;
        greenPaint.setColor(SK_ColorGREEN);
        recordingCanvas->drawRect(SkRect::Make(SkIRect::MakeWH(1, 1)), greenPaint);
        picture = recorder.finishRecordingAsPicture();
    }

    sk_sp<SkSpecialImage> srcImg(create_empty_special_image(rContext, 2));

    sk_sp<SkImageFilter> imageFilter(SkImageFilters::Picture(picture));

    SkIPoint offset;
    skif::Context ctx = make_context(SkIRect::MakeXYWH(1,1,1,1), srcImg.get());

    sk_sp<SkSpecialImage> resultImage(
            as_IFB(imageFilter)->filterImage(ctx).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, !resultImage);
}

DEF_TEST(ImageFilterClippedPictureImageFilter, reporter) {
    test_clipped_picture_imagefilter(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterClippedPictureImageFilter_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_clipped_picture_imagefilter(reporter, ctxInfo.directContext());
}
#endif

DEF_TEST(ImageFilterEmptySaveLayer, reporter) {
    // Even when there's an empty saveLayer()/restore(), ensure that an image
    // filter or color filter which affects transparent black still draws.

    SkBitmap bitmap;
    bitmap.allocN32Pixels(10, 10);
    SkCanvas canvas(bitmap);

    SkRTreeFactory factory;
    SkPictureRecorder recorder;

    sk_sp<SkColorFilter> green(SkColorFilters::Blend(SK_ColorGREEN, SkBlendMode::kSrc));
    sk_sp<SkImageFilter> imageFilter(SkImageFilters::ColorFilter(green, nullptr));
    SkPaint imageFilterPaint;
    imageFilterPaint.setImageFilter(std::move(imageFilter));
    SkPaint colorFilterPaint;
    colorFilterPaint.setColorFilter(green);

    SkRect bounds = SkRect::MakeIWH(10, 10);

    SkCanvas* recordingCanvas = recorder.beginRecording(10, 10, &factory);
    recordingCanvas->saveLayer(&bounds, &imageFilterPaint);
    recordingCanvas->restore();
    sk_sp<SkPicture> picture(recorder.finishRecordingAsPicture());

    canvas.clear(0);
    canvas.drawPicture(picture);
    uint32_t pixel = *bitmap.getAddr32(0, 0);
    REPORTER_ASSERT(reporter, pixel == SK_ColorGREEN);

    recordingCanvas = recorder.beginRecording(10, 10, &factory);
    recordingCanvas->saveLayer(nullptr, &imageFilterPaint);
    recordingCanvas->restore();
    sk_sp<SkPicture> picture2(recorder.finishRecordingAsPicture());

    canvas.clear(0);
    canvas.drawPicture(picture2);
    pixel = *bitmap.getAddr32(0, 0);
    REPORTER_ASSERT(reporter, pixel == SK_ColorGREEN);

    recordingCanvas = recorder.beginRecording(10, 10, &factory);
    recordingCanvas->saveLayer(&bounds, &colorFilterPaint);
    recordingCanvas->restore();
    sk_sp<SkPicture> picture3(recorder.finishRecordingAsPicture());

    canvas.clear(0);
    canvas.drawPicture(picture3);
    pixel = *bitmap.getAddr32(0, 0);
    REPORTER_ASSERT(reporter, pixel == SK_ColorGREEN);
}

static void test_huge_blur(SkCanvas* canvas, skiatest::Reporter* reporter) {
    SkBitmap bitmap;
    bitmap.allocN32Pixels(100, 100);
    bitmap.eraseARGB(0, 0, 0, 0);

    // Check that a blur with a very large radius does not crash or assert.
    SkPaint paint;
    paint.setImageFilter(SkImageFilters::Blur(SkIntToScalar(1<<30), SkIntToScalar(1<<30), nullptr));
    canvas->drawImage(bitmap.asImage(), 0, 0, SkSamplingOptions(), &paint);
}

DEF_TEST(HugeBlurImageFilter, reporter) {
    SkBitmap temp;
    temp.allocN32Pixels(100, 100);
    SkCanvas canvas(temp);
    test_huge_blur(&canvas, reporter);
}

DEF_TEST(ImageFilterMatrixConvolutionTest, reporter) {
    SkScalar kernel[1] = { 0 };
    SkScalar gain = SK_Scalar1, bias = 0;
    SkIPoint kernelOffset = SkIPoint::Make(1, 1);

    // Check that an enormous (non-allocatable) kernel gives a nullptr filter.
    sk_sp<SkImageFilter> conv(SkImageFilters::MatrixConvolution(
            SkISize::Make(1<<30, 1<<30), kernel, gain, bias, kernelOffset,
            SkTileMode::kRepeat, false, nullptr));

    REPORTER_ASSERT(reporter, nullptr == conv.get());

    // Check that a nullptr kernel gives a nullptr filter.
    conv = SkImageFilters::MatrixConvolution(
            SkISize::Make(1, 1), nullptr, gain, bias, kernelOffset,
            SkTileMode::kRepeat, false, nullptr);

    REPORTER_ASSERT(reporter, nullptr == conv.get());

    // Check that a kernel width < 1 gives a nullptr filter.
    conv = SkImageFilters::MatrixConvolution(
            SkISize::Make(0, 1), kernel, gain, bias, kernelOffset,
            SkTileMode::kRepeat, false, nullptr);

    REPORTER_ASSERT(reporter, nullptr == conv.get());

    // Check that kernel height < 1 gives a nullptr filter.
    conv = SkImageFilters::MatrixConvolution(
            SkISize::Make(1, -1), kernel, gain, bias, kernelOffset,
            SkTileMode::kRepeat, false, nullptr);

    REPORTER_ASSERT(reporter, nullptr == conv.get());
}

static void test_xfermode_cropped_input(SkSurface* surf, skiatest::Reporter* reporter) {
    auto canvas = surf->getCanvas();
    canvas->clear(SK_ColorRED);

    SkBitmap bitmap;
    bitmap.allocN32Pixels(1, 1);
    bitmap.eraseARGB(255, 255, 255, 255);

    sk_sp<SkColorFilter> green(SkColorFilters::Blend(SK_ColorGREEN, SkBlendMode::kSrcIn));
    sk_sp<SkImageFilter> greenFilter(SkImageFilters::ColorFilter(green, nullptr));
    SkIRect cropRect = SkIRect::MakeEmpty();
    sk_sp<SkImageFilter> croppedOut(SkImageFilters::ColorFilter(green, nullptr, &cropRect));

    // Check that an blend image filter whose input has been cropped out still draws the other
    // input. Also check that drawing with both inputs cropped out doesn't cause a GPU warning.
    SkBlendMode mode = SkBlendMode::kSrcOver;
    sk_sp<SkImageFilter> xfermodeNoFg(SkImageFilters::Blend(
            mode, greenFilter, croppedOut, nullptr));
    sk_sp<SkImageFilter> xfermodeNoBg(SkImageFilters::Blend(
            mode, croppedOut, greenFilter, nullptr));
    sk_sp<SkImageFilter> xfermodeNoFgNoBg(SkImageFilters::Blend(
            mode, croppedOut,  croppedOut, nullptr));

    SkPaint paint;
    paint.setImageFilter(std::move(xfermodeNoFg));
    canvas->drawImage(bitmap.asImage(), 0, 0, SkSamplingOptions(), &paint);   // drawSprite

    // xfermodeNoFg is a src-over blend between a green image and a transparent black image,
    // so should just be green.
    uint32_t pixel;
    SkImageInfo info = SkImageInfo::Make(1, 1, kBGRA_8888_SkColorType, kUnpremul_SkAlphaType);
    surf->readPixels(info, &pixel, 4, 0, 0);
    REPORTER_ASSERT(reporter, pixel == SK_ColorGREEN);

    // xfermodeNoBg is the reverse of the above, but because it's src-over the final blend
    // between transparent black and green is still green.
    canvas->clear(SK_ColorRED); // should be overwritten
    paint.setImageFilter(std::move(xfermodeNoBg));
    canvas->drawImage(bitmap.asImage(), 0, 0, SkSamplingOptions(), &paint);   // drawSprite
    surf->readPixels(info, &pixel, 4, 0, 0);
    REPORTER_ASSERT(reporter, pixel == SK_ColorGREEN);

    // xfermodeNoFgNoBg is a src-over blend of two empty images, so should produce no change
    // to the image.
    canvas->clear(SK_ColorRED); // should not be overwritten
    paint.setImageFilter(std::move(xfermodeNoFgNoBg));
    canvas->drawImage(bitmap.asImage(), 0, 0, SkSamplingOptions(), &paint);   // drawSprite
    surf->readPixels(info, &pixel, 4, 0, 0);
    REPORTER_ASSERT(reporter, pixel == SK_ColorRED);
}

DEF_TEST(ImageFilterNestedSaveLayer, reporter) {
    SkBitmap temp;
    temp.allocN32Pixels(50, 50);
    SkCanvas canvas(temp);
    canvas.clear(0x0);

    SkBitmap bitmap;
    bitmap.allocN32Pixels(10, 10);
    bitmap.eraseColor(SK_ColorGREEN);

    SkMatrix matrix;
    matrix.setScale(SkIntToScalar(2), SkIntToScalar(2));
    matrix.postTranslate(SkIntToScalar(-20), SkIntToScalar(-20));
    sk_sp<SkImageFilter> matrixFilter(
        SkImageFilters::MatrixTransform(matrix, SkSamplingOptions(SkFilterMode::kLinear), nullptr));

    // Test that saveLayer() with a filter nested inside another saveLayer() applies the
    // correct offset to the filter matrix.
    SkRect bounds1 = SkRect::MakeXYWH(10, 10, 30, 30);
    canvas.saveLayer(&bounds1, nullptr);
    SkPaint filterPaint;
    filterPaint.setImageFilter(std::move(matrixFilter));
    SkRect bounds2 = SkRect::MakeXYWH(20, 20, 10, 10);
    canvas.saveLayer(&bounds2, &filterPaint);
    SkPaint greenPaint;
    greenPaint.setColor(SK_ColorGREEN);
    canvas.drawRect(bounds2, greenPaint);
    canvas.restore();
    canvas.restore();
    SkPaint strokePaint;
    strokePaint.setStyle(SkPaint::kStroke_Style);
    strokePaint.setColor(SK_ColorRED);

    SkImageInfo info = SkImageInfo::Make(1, 1, kBGRA_8888_SkColorType, kUnpremul_SkAlphaType);
    uint32_t pixel;
    temp.readPixels(info, &pixel, 4, 25, 25);
    REPORTER_ASSERT(reporter, pixel == SK_ColorGREEN);

    // Test that drawSprite() with a filter nested inside a saveLayer() applies the
    // correct offset to the filter matrix.
    canvas.clear(0x0);
    temp.readPixels(info, &pixel, 4, 25, 25);
    canvas.saveLayer(&bounds1, nullptr);
    canvas.drawImage(bitmap.asImage(), 20, 20, SkSamplingOptions(), &filterPaint); // drawSprite
    canvas.restore();

    temp.readPixels(info, &pixel, 4, 25, 25);
    REPORTER_ASSERT(reporter, pixel == SK_ColorGREEN);
}

DEF_TEST(XfermodeImageFilterCroppedInput, reporter) {
    test_xfermode_cropped_input(SkSurfaces::Raster(SkImageInfo::MakeN32Premul(100, 100)).get(),
                                reporter);
}

static void test_composed_imagefilter_offset(skiatest::Reporter* reporter,
                                             GrRecordingContext* rContext) {
    sk_sp<SkSpecialImage> srcImg(create_empty_special_image(rContext, 100));

    SkIRect cropRect = SkIRect::MakeXYWH(1, 0, 20, 20);
    sk_sp<SkImageFilter> offsetFilter(SkImageFilters::Offset(0, 0, nullptr, &cropRect));
    sk_sp<SkImageFilter> blurFilter(SkImageFilters::Blur(SK_Scalar1, SK_Scalar1,
                                                            nullptr, &cropRect));
    sk_sp<SkImageFilter> composedFilter(SkImageFilters::Compose(std::move(blurFilter),
                                                                std::move(offsetFilter)));
    SkIPoint offset;
    skif::Context ctx = make_context(100, 100, srcImg.get());

    sk_sp<SkSpecialImage> resultImg(
            as_IFB(composedFilter)->filterImage(ctx).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, resultImg);
    REPORTER_ASSERT(reporter, offset.fX == 1 && offset.fY == 0);
}

DEF_TEST(ComposedImageFilterOffset, reporter) {
    test_composed_imagefilter_offset(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ComposedImageFilterOffset_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_composed_imagefilter_offset(reporter, ctxInfo.directContext());
}
#endif

static void test_composed_imagefilter_bounds(skiatest::Reporter* reporter,
                                             GrDirectContext* dContext) {
    // The bounds passed to the inner filter must be filtered by the outer
    // filter, so that the inner filter produces the pixels that the outer
    // filter requires as input. This matters if the outer filter moves pixels.
    // Here, accounting for the outer offset is necessary so that the green
    // pixels of the picture are not clipped.

    SkPictureRecorder recorder;
    SkCanvas* recordingCanvas = recorder.beginRecording(SkRect::MakeIWH(200, 100));
    recordingCanvas->clipRect(SkRect::MakeXYWH(100, 0, 100, 100));
    recordingCanvas->clear(SK_ColorGREEN);
    sk_sp<SkPicture> picture(recorder.finishRecordingAsPicture());
    sk_sp<SkImageFilter> pictureFilter(SkImageFilters::Picture(picture));
    SkIRect cropRect = SkIRect::MakeWH(100, 100);
    sk_sp<SkImageFilter> offsetFilter(SkImageFilters::Offset(-100, 0, nullptr, &cropRect));
    sk_sp<SkImageFilter> composedFilter(SkImageFilters::Compose(std::move(offsetFilter),
                                                                std::move(pictureFilter)));

    sk_sp<SkSpecialImage> sourceImage(create_empty_special_image(dContext, 100));
    skif::Context ctx = make_context(100, 100, sourceImage.get());

    SkIPoint offset;
    sk_sp<SkSpecialImage> result(
            as_IFB(composedFilter)->filterImage(ctx).imageAndOffset(ctx, &offset));
    REPORTER_ASSERT(reporter, offset.isZero());
    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, result->subset().size() == SkISize::Make(100, 100));

    SkBitmap resultBM;
    REPORTER_ASSERT(reporter, special_image_to_bitmap(dContext, result.get(), &resultBM));
    REPORTER_ASSERT(reporter, resultBM.getColor(50, 50) == SK_ColorGREEN);
}

DEF_TEST(ComposedImageFilterBounds, reporter) {
    test_composed_imagefilter_bounds(reporter, nullptr);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ComposedImageFilterBounds_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    test_composed_imagefilter_bounds(reporter, ctxInfo.directContext());
}
#endif

DEF_TEST(ImageFilterCanComputeFastBounds, reporter) {

    {
        SkPoint3 location = SkPoint3::Make(0, 0, SK_Scalar1);
        sk_sp<SkImageFilter> lighting(SkImageFilters::PointLitDiffuse(
                location,  SK_ColorGREEN, 0, 0, nullptr));
        REPORTER_ASSERT(reporter, !lighting->canComputeFastBounds());
    }

    {
        sk_sp<SkImageFilter> gray(make_grayscale(nullptr, nullptr));
        REPORTER_ASSERT(reporter, gray->canComputeFastBounds());
        {
            SkColorFilter* grayCF;
            REPORTER_ASSERT(reporter, gray->asAColorFilter(&grayCF));
            REPORTER_ASSERT(reporter, !as_CFB(grayCF)->affectsTransparentBlack());
            grayCF->unref();
        }
        REPORTER_ASSERT(reporter, gray->canComputeFastBounds());

        sk_sp<SkImageFilter> grayBlur(SkImageFilters::Blur(
                SK_Scalar1, SK_Scalar1, std::move(gray)));
        REPORTER_ASSERT(reporter, grayBlur->canComputeFastBounds());
    }

    {
        float greenMatrix[20] = { 0, 0, 0, 0, 0,
                                  0, 0, 0, 0, 1.0f/255,
                                  0, 0, 0, 0, 0,
                                  0, 0, 0, 0, 1.0f/255
        };
        sk_sp<SkColorFilter> greenCF(SkColorFilters::Matrix(greenMatrix));
        sk_sp<SkImageFilter> green(SkImageFilters::ColorFilter(greenCF, nullptr));

        REPORTER_ASSERT(reporter, as_CFB(greenCF)->affectsTransparentBlack());
        REPORTER_ASSERT(reporter, !green->canComputeFastBounds());

        sk_sp<SkImageFilter> greenBlur(SkImageFilters::Blur(SK_Scalar1, SK_Scalar1,
                                                               std::move(green)));
        REPORTER_ASSERT(reporter, !greenBlur->canComputeFastBounds());
    }

    uint8_t allOne[256], identity[256];
    for (int i = 0; i < 256; ++i) {
        identity[i] = i;
        allOne[i] = 255;
    }

    sk_sp<SkColorFilter> identityCF(SkColorFilters::TableARGB(identity, identity,
                                                              identity, allOne));
    sk_sp<SkImageFilter> identityFilter(SkImageFilters::ColorFilter(identityCF, nullptr));
    REPORTER_ASSERT(reporter, !as_CFB(identityCF)->affectsTransparentBlack());
    REPORTER_ASSERT(reporter, identityFilter->canComputeFastBounds());

    sk_sp<SkColorFilter> forceOpaqueCF(SkColorFilters::TableARGB(allOne, identity,
                                                                 identity, identity));
    sk_sp<SkImageFilter> forceOpaque(SkImageFilters::ColorFilter(forceOpaqueCF, nullptr));
    REPORTER_ASSERT(reporter, as_CFB(forceOpaqueCF)->affectsTransparentBlack());
    REPORTER_ASSERT(reporter, !forceOpaque->canComputeFastBounds());
}

// Verify that SkImageSource survives serialization
DEF_TEST(ImageFilterImageSourceSerialization, reporter) {
    auto surface(SkSurfaces::Raster(SkImageInfo::MakeN32Premul(10, 10)));
    surface->getCanvas()->clear(SK_ColorGREEN);
    sk_sp<SkImage> image(surface->makeImageSnapshot());
    sk_sp<SkImageFilter> filter(SkImageFilters::Image(std::move(image), SkFilterMode::kNearest));

    SkSerialProcs sProcs;
    sProcs.fImageProc = [](SkImage* img, void*) -> sk_sp<const SkData> {
#if defined(SK_CODEC_ENCODES_PNG_WITH_RUST)
        return SkPngRustEncoder::Encode(nullptr, img, SkPngRustEncoder::Options{});
#else
        return SkPngEncoder::Encode(nullptr, img, SkPngEncoder::Options{});
#endif
    };
    sk_sp<SkData> data(filter->serialize(&sProcs));

    SkDeserialProcs dProcs;
    dProcs.fImageDataProc =
            [](sk_sp<SkData> data, std::optional<SkAlphaType> alphaType, void*) -> sk_sp<SkImage> {
#if defined(SK_CODEC_DECODES_PNG_WITH_RUST)
        std::unique_ptr<SkStream> stream = SkMemoryStream::Make(data);
        auto codec = SkPngRustDecoder::Decode(std::move(stream), nullptr, nullptr);
#else
        auto codec = SkPngDecoder::Decode(data, nullptr, nullptr);
#endif
        return SkCodecs::DeferredImage(std::move(codec), alphaType);
    };

    sk_sp<SkImageFilter> unflattenedFilter =
            SkImageFilter::Deserialize(data->data(), data->size(), &dProcs);
    REPORTER_ASSERT(reporter, unflattenedFilter);

    SkBitmap bm;
    bm.allocN32Pixels(10, 10);
    bm.eraseColor(SK_ColorBLUE);
    SkPaint paint;
    paint.setColor(SK_ColorRED);
    paint.setImageFilter(unflattenedFilter);

    SkCanvas canvas(bm);
    canvas.drawRect(SkRect::MakeIWH(10, 10), paint);
    REPORTER_ASSERT(reporter, *bm.getAddr32(0, 0) == SkPreMultiplyColor(SK_ColorGREEN));
}

DEF_TEST(ImageFilterImageSourceUninitialized, r) {
    sk_sp<SkData> data(GetResourceAsData("crbug769134.fil"));
    if (!data) {
        return;
    }
    sk_sp<SkImageFilter> unflattenedFilter = SkImageFilter::Deserialize(data->data(), data->size());
    // This will fail. More importantly, msan will verify that we did not
    // compare against uninitialized memory.
    REPORTER_ASSERT(r, !unflattenedFilter);
}

static void test_large_blur_input(skiatest::Reporter* reporter, SkCanvas* canvas) {
    SkBitmap largeBmp;
    int largeW = 5000;
    int largeH = 5000;
#if defined(SK_GANESH)
    // If we're GPU-backed make the bitmap too large to be converted into a texture.
    if (auto ctx = canvas->recordingContext()) {
        largeW = ctx->priv().caps()->maxTextureSize() + 1;
    }
#endif

    largeBmp.allocN32Pixels(largeW, largeH);
    largeBmp.eraseColor(0);
    if (!largeBmp.getPixels()) {
        ERRORF(reporter, "Failed to allocate large bmp.");
        return;
    }

    sk_sp<SkImage> largeImage(largeBmp.asImage());
    if (!largeImage) {
        ERRORF(reporter, "Failed to create large image.");
        return;
    }

    sk_sp<SkImageFilter> largeSource(SkImageFilters::Image(std::move(largeImage), {}));
    if (!largeSource) {
        ERRORF(reporter, "Failed to create large SkImageSource.");
        return;
    }

    sk_sp<SkImageFilter> blur(SkImageFilters::Blur(10.f, 10.f, std::move(largeSource)));
    if (!blur) {
        ERRORF(reporter, "Failed to create SkBlurImageFilter.");
        return;
    }

    SkPaint paint;
    paint.setImageFilter(std::move(blur));

    // This should not crash (http://crbug.com/570479).
    canvas->drawRect(SkRect::MakeIWH(largeW, largeH), paint);
}

DEF_TEST(ImageFilterBlurLargeImage, reporter) {
    auto surface(SkSurfaces::Raster(SkImageInfo::MakeN32Premul(100, 100)));
    test_large_blur_input(reporter, surface->getCanvas());
}

static void test_make_with_filter(
        skiatest::Reporter* reporter,
        const std::function<sk_sp<SkSurface>(int width, int height)>& createSurface,
        const std::function<sk_sp<SkImage>(sk_sp<SkImage> src,
                                           const SkImageFilter* filter,
                                           const SkIRect& subset,
                                           const SkIRect& clipBounds,
                                           SkIRect* outSubset,
                                           SkIPoint* offset)>& makeWithFilter) {
    sk_sp<SkSurface> surface(createSurface(192, 128));
    surface->getCanvas()->clear(SK_ColorRED);
    SkPaint bluePaint;
    bluePaint.setColor(SK_ColorBLUE);
    SkIRect subset = SkIRect::MakeXYWH(25, 20, 50, 50);
    surface->getCanvas()->drawRect(SkRect::Make(subset), bluePaint);
    sk_sp<SkImage> sourceImage = surface->makeImageSnapshot();

    sk_sp<SkImageFilter> filter = make_grayscale(nullptr, nullptr);
    SkIRect clipBounds = SkIRect::MakeXYWH(30, 35, 100, 100);
    SkIRect outSubset;
    SkIPoint offset;
    sk_sp<SkImage> result;

    result = makeWithFilter(sourceImage, nullptr, subset, clipBounds, &outSubset, &offset);
    REPORTER_ASSERT(reporter, !result);  // filter is required

    result = makeWithFilter(sourceImage, filter.get(), subset, clipBounds, nullptr, &offset);
    REPORTER_ASSERT(reporter, !result);  // outSubset is required

    result = makeWithFilter(sourceImage, filter.get(), subset, clipBounds, &outSubset, nullptr);
    REPORTER_ASSERT(reporter, !result);  // offset is required

    SkIRect bigSubset = SkIRect::MakeXYWH(-10000, -10000, 20000, 20000);
    result = makeWithFilter(sourceImage, filter.get(), bigSubset, clipBounds, &outSubset, &offset);
    REPORTER_ASSERT(reporter, !result);  // subset needs to be w/in source's bounds

    const SkIRect kEmpty = SkIRect::MakeEmpty();
    result = makeWithFilter(sourceImage, filter.get(), kEmpty, clipBounds, &outSubset, &offset);
    REPORTER_ASSERT(reporter, !result);  // subset can't be empty

    result = makeWithFilter(sourceImage, filter.get(), subset, kEmpty, &outSubset, &offset);
    REPORTER_ASSERT(reporter, !result);  // clipBounds can't be empty

    const SkIRect kLeftField = SkIRect::MakeXYWH(-1000, 0, 100, 100);
    result = makeWithFilter(sourceImage, filter.get(), subset, kLeftField, &outSubset, &offset);
    REPORTER_ASSERT(reporter, !result);

    result = makeWithFilter(sourceImage, filter.get(), subset, clipBounds, &outSubset, &offset);

    REPORTER_ASSERT(reporter, result);
    REPORTER_ASSERT(reporter, result->bounds().contains(outSubset));
    SkIRect destRect = SkIRect::MakeXYWH(offset.x(), offset.y(),
                                         outSubset.width(), outSubset.height());
    REPORTER_ASSERT(reporter, clipBounds.contains(destRect));

    // In GPU-mode, this case creates a special image with a backing size that differs from
    // the content size
    {
        clipBounds.setXYWH(0, 0, 170, 100);
        subset.setXYWH(0, 0, 160, 90);

        filter = SkImageFilters::Blend(SkBlendMode::kSrcOver, nullptr);
        result = makeWithFilter(sourceImage, filter.get(), subset, clipBounds, &outSubset, &offset);
        REPORTER_ASSERT(reporter, result);

#if defined(SK_GANESH)
        // In Ganesh, we want the result image (and all intermediate steps) to have used the same
        // origin as the original surface.
        if (result && as_IB(result)->isGaneshBacked()) {
            SkImage_GaneshBase* base = static_cast<SkImage_GaneshBase*>(result.get());
            REPORTER_ASSERT(reporter, base->origin() == kTestSurfaceOrigin);
        }
#endif
    }
}

DEF_TEST(ImageFilterMakeWithFilter, reporter) {
    auto createRasterSurface = [](int width, int height) -> sk_sp<SkSurface> {
        const SkImageInfo info = SkImageInfo::MakeN32(width, height, kOpaque_SkAlphaType);
        return SkSurfaces::Raster(info);
    };

    auto raster = [](sk_sp<SkImage> src,
                     const SkImageFilter* filter,
                     const SkIRect& subset,
                     const SkIRect& clipBounds,
                     SkIRect* outSubset,
                     SkIPoint* offset) -> sk_sp<SkImage> {
                         return SkImages::MakeWithFilter(std::move(src),
                                                         filter,
                                                         subset,
                                                         clipBounds,
                                                         outSubset,
                                                         offset);
                     };

    test_make_with_filter(reporter, createRasterSurface, raster);
}

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMakeWithFilter_Ganesh,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    GrRecordingContext* rContext = ctxInfo.directContext();

    auto createGaneshSurface = [rContext](int width, int height) -> sk_sp<SkSurface> {
        const SkImageInfo info = SkImageInfo::MakeN32(width, height, kOpaque_SkAlphaType);
        return SkSurfaces::RenderTarget(
                rContext, skgpu::Budgeted::kNo, info, 0, kTestSurfaceOrigin, nullptr);
    };

    auto ganesh = [rContext](sk_sp<SkImage> src,
                             const SkImageFilter* filter,
                             const SkIRect& subset,
                             const SkIRect& clipBounds,
                             SkIRect* outSubset,
                             SkIPoint* offset) -> sk_sp<SkImage> {
         return SkImages::MakeWithFilter(rContext,
                                         std::move(src),
                                         filter,
                                         subset,
                                         clipBounds,
                                         outSubset,
                                         offset);
    };

    test_make_with_filter(reporter, createGaneshSurface, ganesh);
}
#endif

#if defined(SK_GRAPHITE)

DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMakeWithFilter_Graphite,
                                         reporter,
                                         context,
                                         CtsEnforcement::kApiLevel_202404) {
    std::unique_ptr<skgpu::graphite::Recorder> recorder =
            context->makeRecorder(ToolUtils::CreateTestingRecorderOptions());

    auto createGraphiteSurface = [r = recorder.get()](int width, int height) -> sk_sp<SkSurface> {
        const SkImageInfo info = SkImageInfo::MakeN32(width, height, kPremul_SkAlphaType);
        return SkSurfaces::RenderTarget(r, info);
    };

    auto graphite = [r = recorder.get()](sk_sp<SkImage> src,
                                         const SkImageFilter* filter,
                                         const SkIRect& subset,
                                         const SkIRect& clipBounds,
                                         SkIRect* outSubset,
                                         SkIPoint* offset) -> sk_sp<SkImage> {
        return SkImages::MakeWithFilter(r,
                                        std::move(src),
                                        filter,
                                        subset,
                                        clipBounds,
                                        outSubset,
                                        offset);
    };

    test_make_with_filter(reporter, createGraphiteSurface, graphite);
}

// See b/549741762 - Normal image filtering in Graphite creates TextureProxies that are instantiated
// with scratch resources. The SkImage returned from MakeWithFilter() cannot be scratch, since it
// is going to the client for likely reuse. If it is assigned a scratch texture, then later
// recordings may incorrectly overwrite the contents of the scratch texture.
DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMakeWithFilter_ScratchReuse_Graphite,
                                         reporter, context, CtsEnforcement::kNextRelease) {
    std::unique_ptr<skgpu::graphite::Recorder> recorder =
            context->makeRecorder(ToolUtils::CreateTestingRecorderOptions());

    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(
            recorder.get(),
            SkImageInfo::Make({16, 8}, kRGBA_8888_SkColorType, kPremul_SkAlphaType));

    sk_sp<SkImageFilter> filterCyan = SkImageFilters::Shader(SkShaders::Color(SK_ColorCYAN));
    sk_sp<SkImageFilter> filterMagenta = SkImageFilters::Shader(SkShaders::Color(SK_ColorMAGENTA));

    // First, make the cyan image filter result, where we also draw the resulting SkImage in the
    // same Recorder that produced it. Before fixing b/549741762, this tricked the
    // ScratchResourceManager into instantiating it as a scratch texture.
    sk_sp<SkImage> cyanFilterImage;
    SkIRect cyanSubset;
    SkIPoint cyanOffset;
    {
        // NOTE The source image is ignored for these solid-color image filters.
        cyanFilterImage = SkImages::MakeWithFilter(recorder.get(),
                                                   surface->makeTemporaryImage(),
                                                   filterCyan.get(),
                                                   surface->imageInfo().bounds(),
                                                   SkIRect::MakeWH(8, 8),
                                                   &cyanSubset,
                                                   &cyanOffset);
        REPORTER_ASSERT(reporter, SkToBool(cyanFilterImage));

        if (cyanFilterImage) {
            // Like other image factories returning Graphite-backed SkImages to a client, the
            // underlying TextureProxy should be instantiated upon return, be non-shareable, and
            // be non-budgeted.
            REPORTER_ASSERT(reporter,
                            as_IB(cyanFilterImage)->type() == SkImage_Base::Type::kGraphite);
            auto graphiteImage = static_cast<skgpu::graphite::Image*>(cyanFilterImage.get());
            auto proxy = graphiteImage->textureProxyView().proxy();
            REPORTER_ASSERT(reporter, proxy->isInstantiated());
            if (proxy->isInstantiated()) {
                REPORTER_ASSERT(reporter, proxy->texture()->budgeted() == skgpu::Budgeted::kNo);
                REPORTER_ASSERT(reporter,
                                proxy->texture()->shareable() == skgpu::graphite::Shareable::kNo);
            }
        }

        // Now draw back to surface at (0,0), which should fill left half with cyan.
        surface->getCanvas()->drawImageRect(cyanFilterImage.get(),
                                            SkRect::Make(cyanSubset),
                                            SkRect::Make(SkIRect::MakePtSize(cyanOffset,
                                                                             cyanSubset.size())),
                                            SkFilterMode::kNearest,
                                            nullptr,
                                            SkCanvas::kStrict_SrcRectConstraint);
        // Snap the Recording and insert it to prepare the resources used by MakeWithFilter()
        std::unique_ptr<skgpu::graphite::Recording> recording = recorder->snap();
        REPORTER_ASSERT(reporter, SkToBool(recording));
        skgpu::graphite::InsertRecordingInfo insertInfo;
        insertInfo.fRecording = recording.get();
        context->insertRecording(insertInfo);
    }

    // Second, use the magenta image filter as part of a save layer to render into the right half
    // of the surface with a texture that definitely should be classified as scratch.
    {
        SkCanvas* canvas = surface->getCanvas();
        canvas->save();
        canvas->clipIRect({8, 0, 16, 8});
        SkPaint layerPaint;
        layerPaint.setImageFilter(filterMagenta);
        canvas->saveLayer(nullptr, &layerPaint);
        canvas->restore();
        canvas->restore();

        // Snap the Recording and insert it to instantiate the layer's scratch texture. The layer's
        // scratch texture and the cyanFilterImage result were crafted to be the same size. If the
        // latter was incorrectly instantiated as a scratch texture, its contents will be replaced
        // with magenta. Future use of cyanFilterImage will then draw incorrectly.
        std::unique_ptr<skgpu::graphite::Recording> recording = recorder->snap();
        REPORTER_ASSERT(reporter, SkToBool(recording));
        skgpu::graphite::InsertRecordingInfo insertInfo;
        insertInfo.fRecording = recording.get();
        context->insertRecording(insertInfo);
    }

    // Redraw the cyan image on both the left and right-hand side. If everything works correctly,
    // this should be a no-op for the left side and replace the RHS with cyan to leave `surface`
    // completely cyan. If the image was corrupted, the LHS will turn magenta instead.
    // (and if it's neither solid cyan (correct) or solid magenta (expected corruption), then
    //  something extra bad is happening!)
    {
        SkCanvas* canvas = surface->getCanvas();
        canvas->save();
        surface->getCanvas()->drawImageRect(cyanFilterImage.get(),
                                            SkRect::Make(cyanSubset),
                                            SkRect::Make(SkIRect::MakePtSize(cyanOffset,
                                                                             cyanSubset.size())),
                                            SkFilterMode::kNearest,
                                            nullptr,
                                            SkCanvas::kStrict_SrcRectConstraint);
        canvas->translate(8, 0);
        surface->getCanvas()->drawImageRect(cyanFilterImage.get(),
                                            SkRect::Make(cyanSubset),
                                            SkRect::Make(SkIRect::MakePtSize(cyanOffset,
                                                                             cyanSubset.size())),
                                            SkFilterMode::kNearest,
                                            nullptr,
                                            SkCanvas::kStrict_SrcRectConstraint);
        canvas->restore();

        // Insert the recording before doing the test readback
        std::unique_ptr<skgpu::graphite::Recording> recording = recorder->snap();
        REPORTER_ASSERT(reporter, SkToBool(recording));
        skgpu::graphite::InsertRecordingInfo insertInfo;
        insertInfo.fRecording = recording.get();
        context->insertRecording(insertInfo);
    }

    // Readback and confirm the image is cyan
    SkBitmap dst;
    dst.allocPixels(surface->imageInfo());
    if (!surface->readPixels(dst, 0, 0)) {
        SKIA_LOG_D("Read pixels failed"); // Probably a protected context
        return;
    }

    bool allCyan = true;
    bool allMagenta = true;
    for (int y = 0; y < dst.height(); ++y) {
        for (int x = 0; x < dst.width(); ++x) {
            SkColor c = dst.getColor(x, y);
            if (c != SK_ColorCYAN) {
                allCyan = false;
            }
            if (c != SK_ColorMAGENTA) {
                allMagenta = false;
            }
        }
    }
    SkASSERT(!(allCyan && allMagenta)); // That would be a superposition of colors...
    REPORTER_ASSERT(reporter, allCyan,
                    "MakeWithFilter image was corrupted, all magenta = %d", allMagenta);
}

#endif

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterHugeBlur_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    sk_sp<SkSurface> surf(SkSurfaces::RenderTarget(
            ctxInfo.directContext(), skgpu::Budgeted::kNo, SkImageInfo::MakeN32Premul(100, 100)));

    SkCanvas* canvas = surf->getCanvas();

    test_huge_blur(canvas, reporter);
}

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(XfermodeImageFilterCroppedInput_Gpu,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNever) {
    sk_sp<SkSurface> surf(SkSurfaces::RenderTarget(
            ctxInfo.directContext(),
            skgpu::Budgeted::kNo,
            SkImageInfo::Make(1, 1, kRGBA_8888_SkColorType, kPremul_SkAlphaType)));

    test_xfermode_cropped_input(surf.get(), reporter);
}

DEF_GANESH_TEST_FOR_ALL_CONTEXTS(ImageFilterBlurLargeImage_Gpu,
                                 reporter,
                                 ctxInfo,
                                 CtsEnforcement::kNever) {
    auto surface(SkSurfaces::RenderTarget(
            ctxInfo.directContext(),
            skgpu::Budgeted::kYes,
            SkImageInfo::Make(100, 100, kRGBA_8888_SkColorType, kPremul_SkAlphaType)));
    test_large_blur_input(reporter, surface->getCanvas());
}
#endif

/*
 *  Test that colorfilterimagefilter does not require its CTM to be decomposed when it has more
 *  than just scale/translate, but that other filters do.
 */
DEF_TEST(ImageFilterComplexCTM, reporter) {
    // just need a colorfilter to exercise the corresponding imagefilter
    sk_sp<SkColorFilter> cf = SkColorFilters::Blend(SK_ColorRED, SkBlendMode::kSrcATop);
    sk_sp<SkImageFilter> cfif = SkImageFilters::ColorFilter(cf, nullptr);    // can handle
    sk_sp<SkImageFilter> blif = SkImageFilters::Blur(3, 3, nullptr);         // cannot handle
    using MatrixCapability = SkImageFilter_Base::MatrixCapability;

    struct {
        sk_sp<SkImageFilter> fFilter;
        MatrixCapability     fExpectCapability;
    } recs[] = {
        { cfif,                                  MatrixCapability::kComplex },
        { SkImageFilters::ColorFilter(cf, cfif), MatrixCapability::kComplex },
        { SkImageFilters::Merge(cfif, cfif),     MatrixCapability::kComplex },
        { SkImageFilters::Compose(cfif, cfif),   MatrixCapability::kComplex },

        { blif,                                  MatrixCapability::kScaleTranslate },
        { SkImageFilters::Blur(3, 3, cfif),      MatrixCapability::kScaleTranslate },
        { SkImageFilters::ColorFilter(cf, blif), MatrixCapability::kScaleTranslate },
        { SkImageFilters::Merge(cfif, blif),     MatrixCapability::kScaleTranslate },
        { SkImageFilters::Compose(blif, cfif),   MatrixCapability::kScaleTranslate },
    };

    for (const auto& rec : recs) {
        const MatrixCapability capability = as_IFB(rec.fFilter)->getCTMCapability();
        REPORTER_ASSERT(reporter, capability == rec.fExpectCapability);
    }
}

// Test SkXfermodeImageFilter::filterBounds with different blending modes.
DEF_TEST(XfermodeImageFilterBounds, reporter) {
    SkIRect background_rect = SkIRect::MakeXYWH(0, 0, 100, 100);
    SkIRect foreground_rect = SkIRect::MakeXYWH(50, 50, 100, 100);
    sk_sp<SkImageFilter> background = SkImageFilters::Crop(SkRect::Make(background_rect), nullptr);
    sk_sp<SkImageFilter> foreground = SkImageFilters::Crop(SkRect::Make(foreground_rect), nullptr);

    std::array<SkIRect, kSkBlendModeCount> expectedBounds;
    // Expect union of input rects by default.
    for (int i = 0; i < kSkBlendModeCount; ++i) {
        expectedBounds[i] = background_rect;
        expectedBounds[i].join(foreground_rect);
    }

    SkIRect intersection = background_rect;
    intersection.intersect(foreground_rect);
    expectedBounds[static_cast<int>(SkBlendMode::kClear)] = SkIRect::MakeEmpty();
    expectedBounds[static_cast<int>(SkBlendMode::kSrc)] = foreground_rect;
    expectedBounds[static_cast<int>(SkBlendMode::kDst)] = background_rect;
    expectedBounds[static_cast<int>(SkBlendMode::kSrcIn)] = intersection;
    expectedBounds[static_cast<int>(SkBlendMode::kDstIn)] = intersection;
    expectedBounds[static_cast<int>(SkBlendMode::kSrcOut)] = foreground_rect;
    expectedBounds[static_cast<int>(SkBlendMode::kDstOut)] = background_rect;
    expectedBounds[static_cast<int>(SkBlendMode::kSrcATop)] = background_rect;
    expectedBounds[static_cast<int>(SkBlendMode::kDstATop)] = foreground_rect;
    expectedBounds[static_cast<int>(SkBlendMode::kModulate)] = intersection;

    // Use a very large input bounds so that the crop rects stored in 'background' and 'foreground'
    // aren't restricted.
    SkIRect src = SkRectPriv::MakeILarge();
    for (int i = 0; i < kSkBlendModeCount; ++i) {
        sk_sp<SkImageFilter> xfermode(SkImageFilters::Blend(static_cast<SkBlendMode>(i),
                                                            background, foreground, nullptr));
        auto bounds = xfermode->filterBounds(src, SkMatrix::I(),
                                             SkImageFilter::kForward_MapDirection, nullptr);
        REPORTER_ASSERT(reporter, bounds == expectedBounds[i]);
    }

    // Test empty intersection.
    sk_sp<SkImageFilter> background2 =
            SkImageFilters::Crop(SkRect::MakeXYWH(0, 0, 20, 20), nullptr);
    sk_sp<SkImageFilter> foreground2 =
            SkImageFilters::Crop(SkRect::MakeXYWH(40, 40, 50, 50), nullptr);
    sk_sp<SkImageFilter> xfermode(SkImageFilters::Blend(
            SkBlendMode::kSrcIn, std::move(background2), std::move(foreground2), nullptr));
    auto bounds = xfermode->filterBounds(src, SkMatrix::I(),
                                         SkImageFilter::kForward_MapDirection, nullptr);
    REPORTER_ASSERT(reporter, bounds.isEmpty());
}

DEF_TEST(OffsetImageFilterBounds, reporter) {
    const SkIRect src = SkIRect::MakeXYWH(0, 0, 100, 100);
    const SkVector srcOffset = {-50.5f, -50.5f};
    sk_sp<SkImageFilter> offset(SkImageFilters::Offset(srcOffset.fX, srcOffset.fY, nullptr));

    // Because the offset has a fractional component, the final output and required input bounds
    // will be rounded out to include an extra pixel.
    SkIRect expectedForward = SkRect::Make(src).makeOffset(srcOffset.fX, srcOffset.fY).roundOut();
    SkIRect boundsForward = offset->filterBounds(src, SkMatrix::I(),
                                                 SkImageFilter::kForward_MapDirection, nullptr);
    REPORTER_ASSERT(reporter, boundsForward == expectedForward);

    SkIRect expectedReverse = SkRect::Make(src).makeOffset(-srcOffset.fX, -srcOffset.fY).roundOut();

    // Intersect 'expectedReverse' with the source because we are passing &src in as the known
    // input bounds, which is the bounds of non-transparent pixels that can be moved by the offset.
    // While the ::Offset filter could show all pixels inside 'expectedReverse' given that 'src'
    // is also the target device output of the filter, the required input can be made tighter.
    SkAssertResult(expectedReverse.intersect(src));

    SkIRect boundsReverse = offset->filterBounds(src, SkMatrix::I(),
                                                 SkImageFilter::kReverse_MapDirection, &src);
    REPORTER_ASSERT(reporter, boundsReverse == expectedReverse);
}

DEF_TEST(OffsetImageFilterBoundsNoOverflow, reporter) {
    const SkIRect src = SkIRect::MakeXYWH(-10.f, -10.f, 20.f, 20.f);
    const SkScalar bigOffset = SkIntToScalar(std::numeric_limits<int>::max()) * 2.f / 3.f;

    sk_sp<SkImageFilter> filter =
            SkImageFilters::Blend(SkBlendMode::kSrcOver,
                                  SkImageFilters::Offset(-bigOffset, -bigOffset, nullptr),
                                  SkImageFilters::Offset(bigOffset, bigOffset, nullptr));
    SkIRect boundsForward = filter->filterBounds(src, SkMatrix::I(),
                                                 SkImageFilter::kForward_MapDirection, nullptr);
    // NOTE: isEmpty() will return true even if the l/r or t/b didn't overflow but the dimensions
    // would overflow an int32. However, when isEmpty64() is false, it means the actual edge coords
    // are valid, which is good enough for our purposes (and gfx::Rect has its own strategies for
    // ensuring such a rectangle doesn't get accidentally treated as empty during chromium's
    // conversions).
    REPORTER_ASSERT(reporter, !boundsForward.isEmpty64());

    // When querying with unbounded input content, it should not overflow and should not be empty.
    SkIRect boundsReverse = filter->filterBounds(src, SkMatrix::I(),
                                                 SkImageFilter::kReverse_MapDirection, nullptr);
    REPORTER_ASSERT(reporter, !boundsReverse.isEmpty64());

    // However in this case, when 'src' is also passed as the content bounds, the ::Offset() filters
    // detect that they would be transparent black. This propagates up to the src-over blend and
    // the entire graph is identified as empty.
    boundsReverse = filter->filterBounds(src, SkMatrix::I(),
                                         SkImageFilter::kReverse_MapDirection, &src);
    REPORTER_ASSERT(reporter, boundsReverse.isEmpty64());
}

static void test_arithmetic_bounds(skiatest::Reporter* reporter, float k1, float k2, float k3,
                                   float k4, sk_sp<SkImageFilter> background,
                                   sk_sp<SkImageFilter> foreground,
                                   const SkIRect* crop, const SkIRect& expected) {
    sk_sp<SkImageFilter> arithmetic(SkImageFilters::Arithmetic(
            k1, k2, k3, k4, false, std::move(background), std::move(foreground), crop));
    // Use a very large input bounds so that the crop rects stored in 'background' and 'foreground'
    // aren't restricted.
    SkIRect src = SkRectPriv::MakeILarge();
    SkIRect bounds = arithmetic->filterBounds(src, SkMatrix::I(),
                                              SkImageFilter::kForward_MapDirection, nullptr);
    REPORTER_ASSERT(reporter, expected == bounds);
}

static void test_arithmetic_combinations(skiatest::Reporter* reporter, float v) {
    SkIRect bgRect = SkIRect::MakeXYWH(0, 0, 100, 100);
    SkIRect fgRect = SkIRect::MakeXYWH(50, 50, 100, 100);
    sk_sp<SkImageFilter> background = SkImageFilters::Crop(SkRect::Make(bgRect), nullptr);
    sk_sp<SkImageFilter> foreground = SkImageFilters::Crop(SkRect::Make(fgRect), nullptr);

    SkIRect unionRect = bgRect;
    unionRect.join(fgRect);
    SkIRect intersection = bgRect;
    intersection.intersect(fgRect);

    // Test with crop. When k4 is non-zero, the result is expected to be cropRect
    // regardless of inputs because the filter affects the whole crop area. When there is no crop
    // rect, it should report an effectively infinite output.
    static const SkIRect kInf = SkRectPriv::MakeILarge();
    test_arithmetic_bounds(reporter, 0, 0, 0, 0, background, foreground, nullptr,
                           SkIRect::MakeEmpty());
    test_arithmetic_bounds(reporter, 0, 0, 0, v, background, foreground, nullptr, kInf);
    test_arithmetic_bounds(reporter, 0, 0, v, 0, background, foreground, nullptr, bgRect);
    test_arithmetic_bounds(reporter, 0, 0, v, v, background, foreground, nullptr, kInf);
    test_arithmetic_bounds(reporter, 0, v, 0, 0, background, foreground, nullptr, fgRect);
    test_arithmetic_bounds(reporter, 0, v, 0, v, background, foreground, nullptr, kInf);
    test_arithmetic_bounds(reporter, 0, v, v, 0, background, foreground, nullptr, unionRect);
    test_arithmetic_bounds(reporter, 0, v, v, v, background, foreground, nullptr, kInf);
    test_arithmetic_bounds(reporter, v, 0, 0, 0, background, foreground, nullptr, intersection);
    test_arithmetic_bounds(reporter, v, 0, 0, v, background, foreground, nullptr, kInf);
    test_arithmetic_bounds(reporter, v, 0, v, 0, background, foreground, nullptr, bgRect);
    test_arithmetic_bounds(reporter, v, 0, v, v, background, foreground, nullptr, kInf);
    test_arithmetic_bounds(reporter, v, v, 0, 0, background, foreground, nullptr, fgRect);
    test_arithmetic_bounds(reporter, v, v, 0, v, background, foreground, nullptr, kInf);
    test_arithmetic_bounds(reporter, v, v, v, 0, background, foreground, nullptr, unionRect);
    test_arithmetic_bounds(reporter, v, v, v, v, background, foreground, nullptr, kInf);

    SkIRect cropRect = SkIRect::MakeXYWH(-111, -222, 333, 444);
    test_arithmetic_bounds(reporter, 0, 0, 0, 0, background, foreground, &cropRect,
                           SkIRect::MakeEmpty());
    test_arithmetic_bounds(reporter, 0, 0, 0, v, background, foreground, &cropRect, cropRect);
    test_arithmetic_bounds(reporter, 0, 0, v, 0, background, foreground, &cropRect, bgRect);
    test_arithmetic_bounds(reporter, 0, 0, v, v, background, foreground, &cropRect, cropRect);
    test_arithmetic_bounds(reporter, 0, v, 0, 0, background, foreground, &cropRect, fgRect);
    test_arithmetic_bounds(reporter, 0, v, 0, v, background, foreground, &cropRect, cropRect);
    test_arithmetic_bounds(reporter, 0, v, v, 0, background, foreground, &cropRect, unionRect);
    test_arithmetic_bounds(reporter, 0, v, v, v, background, foreground, &cropRect, cropRect);
    test_arithmetic_bounds(reporter, v, 0, 0, 0, background, foreground, &cropRect, intersection);
    test_arithmetic_bounds(reporter, v, 0, 0, v, background, foreground, &cropRect, cropRect);
    test_arithmetic_bounds(reporter, v, 0, v, 0, background, foreground, &cropRect, bgRect);
    test_arithmetic_bounds(reporter, v, 0, v, v, background, foreground, &cropRect, cropRect);
    test_arithmetic_bounds(reporter, v, v, 0, 0, background, foreground, &cropRect, fgRect);
    test_arithmetic_bounds(reporter, v, v, 0, v, background, foreground, &cropRect, cropRect);
    test_arithmetic_bounds(reporter, v, v, v, 0, background, foreground, &cropRect, unionRect);
    test_arithmetic_bounds(reporter, v, v, v, v, background, foreground, &cropRect, cropRect);
}

// Test SkArithmeticImageFilter::filterBounds with different blending modes.
DEF_TEST(ArithmeticImageFilterBounds, reporter) {
    test_arithmetic_combinations(reporter, 1);
    test_arithmetic_combinations(reporter, 0.5);
}

// Test SkDisplacementMapEffect::filterBounds.
DEF_TEST(DisplacementMapBounds, reporter) {
    SkIRect floodBounds(SkIRect::MakeXYWH(20, 30, 10, 10));
    sk_sp<SkImageFilter> flood(SkImageFilters::Shader(SkShaders::Color(SK_ColorGREEN),
                                                      &floodBounds));
    SkIRect tilingBounds(SkIRect::MakeXYWH(0, 0, 200, 100));
    sk_sp<SkImageFilter> tiling(SkImageFilters::Tile(SkRect::Make(floodBounds),
                                                     SkRect::Make(tilingBounds),
                                                     flood));
    sk_sp<SkImageFilter> displace(SkImageFilters::DisplacementMap(SkColorChannel::kR,
                                                                  SkColorChannel::kB,
                                                                  20.0f, nullptr, tiling));

    // The filter graph rooted at 'displace' uses the dynamic source image for the displacement
    // component of ::DisplacementMap, modifying the color component produced by the ::Tile. The
    // output of the tiling filter will be 'tilingBounds', regardless of its input, so 'floodBounds'
    // has no effect on the output. Since 'tiling' doesn't reference any dynamic source image, it
    // also will not affect the required input bounds. The displacement map is sampled 1-to-1
    // with the output pixels, and covers the output unless the color's output makes that impossible
    // and the output is a subset of the desired output. Thus, the displacement can impact the
    // reported output bounds.
    SkIRect input(SkIRect::MakeXYWH(20, 30, 40, 50));

    // 'input' is the desired output, which directly constrains the displacement component in this
    // specific filter graph.
    SkIRect actualInput = displace->filterBounds(input, SkMatrix::I(),
                                                 SkImageFilter::kReverse_MapDirection);
    REPORTER_ASSERT(reporter, input == actualInput);

    // 'input' is the content bounds, which don't affect output bounds because it's only referenced
    // by the displacement component and not the color component.
    SkIRect actualOutput = displace->filterBounds(input, SkMatrix::I(),
                                                  SkImageFilter::kForward_MapDirection);
    REPORTER_ASSERT(reporter, tilingBounds.makeOutset(10, 10) == actualOutput);
}

// Test SkImageSource::filterBounds.
DEF_TEST(ImageSourceBounds, reporter) {
    sk_sp<SkImage> image(make_gradient_circle(64, 64).asImage());
    // Default src and dst rects.
    sk_sp<SkImageFilter> source1(SkImageFilters::Image(image, SkFilterMode::kNearest));
    SkIRect imageBounds = SkIRect::MakeWH(64, 64);
    SkIRect input(SkIRect::MakeXYWH(10, 20, 30, 40));
    REPORTER_ASSERT(reporter,
                    imageBounds == source1->filterBounds(input, SkMatrix::I(),
                                                         SkImageFilter::kForward_MapDirection,
                                                         nullptr));
    REPORTER_ASSERT(reporter,
                    source1->filterBounds(input, SkMatrix::I(),
                                          SkImageFilter::kReverse_MapDirection, &input).isEmpty());
    SkMatrix scale(SkMatrix::Scale(2, 2));
    SkIRect scaledBounds = SkIRect::MakeWH(128, 128);
    REPORTER_ASSERT(reporter,
                    scaledBounds == source1->filterBounds(input, scale,
                                                          SkImageFilter::kForward_MapDirection,
                                                          nullptr));
    REPORTER_ASSERT(reporter,
                    source1->filterBounds(input, scale,
                                          SkImageFilter::kReverse_MapDirection, &input).isEmpty());

    // Specified src and dst rects (which are outside available pixels).
    SkRect src(SkRect::MakeXYWH(0.5, 0.5, 100.5, 100.5));
    SkRect dst(SkRect::MakeXYWH(-10.5, -10.5, 120.5, 120.5));
    sk_sp<SkImageFilter> source2(SkImageFilters::Image(image, src, dst,
                                                       SkSamplingOptions(SkFilterMode::kLinear,
                                                                         SkMipmapMode::kLinear)));

    SkRect clippedSrc = src;
    SkAssertResult(clippedSrc.intersect(SkRect::Make(image->dimensions())));
    SkRect clippedDst = SkMatrix::RectToRectOrIdentity(src, dst).mapRect(clippedSrc);

    REPORTER_ASSERT(reporter,
                    clippedDst.roundOut() ==
                    source2->filterBounds(input, SkMatrix::I(),
                                          SkImageFilter::kForward_MapDirection, nullptr));
    REPORTER_ASSERT(reporter,
                    source2->filterBounds(input, SkMatrix::I(),
                                          SkImageFilter::kReverse_MapDirection, &input).isEmpty());
    scale.mapRect(&clippedDst);
    scale.mapRect(&clippedSrc);
    REPORTER_ASSERT(reporter,
                    clippedDst.roundOut() ==
                    source2->filterBounds(input, scale,
                                          SkImageFilter::kForward_MapDirection, nullptr));
    REPORTER_ASSERT(reporter,
                    source2->filterBounds(input, scale,
                                          SkImageFilter::kReverse_MapDirection, &input).isEmpty());

    // Null image should produce an empty filter.
    sk_sp<SkImageFilter> nullSource(SkImageFilters::Image(nullptr, SkFilterMode::kNearest));
    REPORTER_ASSERT(reporter, nullSource != nullptr);
    if (nullSource) {
        SkIRect bounds = nullSource->filterBounds(
                input, SkMatrix::I(), SkImageFilter::kForward_MapDirection, nullptr);
        REPORTER_ASSERT(reporter, bounds.isEmpty());
    }
}

// Test SkPictureImageFilter::filterBounds.
DEF_TEST(PictureImageSourceBounds, reporter) {
    SkPictureRecorder recorder;
    SkCanvas* recordingCanvas = recorder.beginRecording(64, 64);

    SkPaint greenPaint;
    greenPaint.setColor(SK_ColorGREEN);
    recordingCanvas->drawRect(SkRect::Make(SkIRect::MakeXYWH(10, 10, 30, 20)), greenPaint);
    sk_sp<SkPicture> picture(recorder.finishRecordingAsPicture());

    // Default target rect.
    sk_sp<SkImageFilter> source1(SkImageFilters::Picture(picture));
    SkIRect pictureBounds = SkIRect::MakeWH(64, 64);
    SkIRect input(SkIRect::MakeXYWH(10, 20, 30, 40));
    REPORTER_ASSERT(reporter,
                    pictureBounds == source1->filterBounds(input, SkMatrix::I(),
                                                           SkImageFilter::kForward_MapDirection,
                                                           nullptr));
    REPORTER_ASSERT(reporter,
                    source1->filterBounds(input, SkMatrix::I(),
                                          SkImageFilter::kReverse_MapDirection, &input).isEmpty());
    SkMatrix scale(SkMatrix::Scale(2, 2));
    SkIRect scaledPictureBounds = SkIRect::MakeWH(128, 128);
    REPORTER_ASSERT(reporter,
                    scaledPictureBounds == source1->filterBounds(input, scale,
                                                                 SkImageFilter::kForward_MapDirection,
                                                                 nullptr));
    REPORTER_ASSERT(reporter,
                    source1->filterBounds(input, scale,
                                          SkImageFilter::kReverse_MapDirection, &input).isEmpty());

    // Specified target rect.
    SkRect targetRect(SkRect::MakeXYWH(9.5, 9.5, 31, 21));
    sk_sp<SkImageFilter> source2(SkImageFilters::Picture(picture, targetRect));
    REPORTER_ASSERT(reporter,
                    targetRect.roundOut() == source2->filterBounds(input, SkMatrix::I(),
                                                                   SkImageFilter::kForward_MapDirection,
                                                                   nullptr));
    REPORTER_ASSERT(reporter,
                    source2->filterBounds(input, SkMatrix::I(),
                                          SkImageFilter::kReverse_MapDirection, &input).isEmpty());
    scale.mapRect(&targetRect);
    REPORTER_ASSERT(reporter,
                    targetRect.roundOut() == source2->filterBounds(input, scale,
                                                                   SkImageFilter::kForward_MapDirection,
                                                                   nullptr));
    REPORTER_ASSERT(reporter,
                    source2->filterBounds(input, scale,
                                          SkImageFilter::kReverse_MapDirection, &input).isEmpty());
}

DEF_TEST(DropShadowImageFilter_Huge, reporter) {
    // Successful if it doesn't crash or trigger ASAN. (crbug.com/1264705)
    auto surf = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(300, 150));

    SkPaint paint;
    paint.setImageFilter(SkImageFilters::DropShadowOnly(
            0.0f, 0.437009f, 14129.6f, 14129.6f, SK_ColorGRAY, nullptr));

    surf->getCanvas()->saveLayer(nullptr, &paint);
    surf->getCanvas()->restore();
}

DEF_TEST(DisplacementImageFilter_InvalidInputs_ReturnsNullptr, reporter) {
    sk_sp<SkImageFilter> valid(SkImageFilters::Shader(SkShaders::Color(SK_ColorGREEN)));
    REPORTER_ASSERT(reporter, valid != nullptr);

    REPORTER_ASSERT(
            reporter,
            nullptr == SkImageFilters::DisplacementMap(SkColorChannel::kR,
                                                       SkColorChannel::kB,
                                                       std::numeric_limits<float>::infinity(),
                                                       valid,
                                                       valid));

    REPORTER_ASSERT(reporter,
                    nullptr == SkImageFilters::DisplacementMap(static_cast<SkColorChannel>(22),
                                                               SkColorChannel::kB,
                                                               5.f,
                                                               valid,
                                                               valid));
}

// Some factories chain smaller factories together. A null input means "use the dynamic source
// image", so if an inner step fails, the factory must fail too instead of passing the null result
// to the next step and returning a valid filter that draws the source image.
DEF_TEST(ImageFilter_CompositeFactoryInnerFailure_ReturnsNullptr, reporter) {
    const SkRect kValidRect = SkRect::MakeWH(10.f, 10.f);
    const SkRect kInvalidRects[] = {
            SkRect::MakeLTRB(-SK_ScalarMax, 0.f, SK_ScalarMax, 10.f),  // finite, width overflows
            SkRect::MakeLTRB(10.f, 0.f, 0.f, 10.f),                    // unsorted
            SkRect::MakeLTRB(0.f, 0.f, SK_ScalarNaN, 10.f),            // non-finite
    };
    const float kInvalidOffsets[] = {SK_ScalarInfinity, -SK_ScalarInfinity, SK_ScalarNaN};
    const float kInvalidSigmas[] = {-1.f, SK_ScalarInfinity, SK_ScalarNaN};
    const SkImageFilters::CropRect kValidCrops[] = {SkImageFilters::CropRect{}, kValidRect};

    const sk_sp<SkImageFilter> kInputs[] = {
            nullptr, SkImageFilters::Shader(SkShaders::Color(SK_ColorGREEN))};
    for (const sk_sp<SkImageFilter>& input : kInputs) {
        skiatest::ReporterContext inputContext(
                reporter, SkString(input ? "explicit input" : "null (source) input"));

        // Tile: a kRepeat crop to 'src' wrapped in a kDecal crop to 'dst'.
        REPORTER_ASSERT(reporter, SkImageFilters::Tile(kValidRect, kValidRect, input));
        for (const SkRect& invalid : kInvalidRects) {
            REPORTER_ASSERT(reporter, !SkImageFilters::Tile(invalid, kValidRect, input));
            REPORTER_ASSERT(reporter, !SkImageFilters::Tile(kValidRect, invalid, input));
        }

        // Offset: a translation wrapped in an optional crop.
        for (const SkImageFilters::CropRect& crop : kValidCrops) {
            REPORTER_ASSERT(reporter, SkImageFilters::Offset(1.f, 1.f, input, crop));
            for (float invalid : kInvalidOffsets) {
                REPORTER_ASSERT(reporter, !SkImageFilters::Offset(invalid, 1.f, input, crop));
                REPORTER_ASSERT(reporter, !SkImageFilters::Offset(1.f, invalid, input, crop));
            }
        }
        for (const SkRect& invalid : kInvalidRects) {
            REPORTER_ASSERT(reporter, !SkImageFilters::Offset(1.f, 1.f, input, invalid));
        }

        // DropShadow[Only]: a blur, color filter, and translation, optionally merged with the
        // input and wrapped in an optional crop.
        for (bool shadowOnly : {false, true}) {
            skiatest::ReporterContext shadowContext(
                    reporter, SkString(shadowOnly ? "DropShadowOnly" : "DropShadow"));
            auto dropShadow = [&](float dx,
                                  float dy,
                                  float sigmaX,
                                  float sigmaY,
                                  const SkImageFilters::CropRect& crop) {
                return shadowOnly ? SkImageFilters::DropShadowOnly(
                                            dx, dy, sigmaX, sigmaY, SK_ColorBLACK, input, crop)
                                  : SkImageFilters::DropShadow(
                                            dx, dy, sigmaX, sigmaY, SK_ColorBLACK, input, crop);
            };
            for (const SkImageFilters::CropRect& crop : kValidCrops) {
                REPORTER_ASSERT(reporter, dropShadow(1.f, 1.f, 1.f, 1.f, crop));
                REPORTER_ASSERT(reporter, dropShadow(1.f, 1.f, 0.f, 0.f, crop));  // 0 is valid
                for (float invalid : kInvalidSigmas) {
                    REPORTER_ASSERT(reporter, !dropShadow(1.f, 1.f, invalid, 1.f, crop));
                    REPORTER_ASSERT(reporter, !dropShadow(1.f, 1.f, 1.f, invalid, crop));
                }
                for (float invalid : kInvalidOffsets) {
                    REPORTER_ASSERT(reporter, !dropShadow(invalid, 1.f, 1.f, 1.f, crop));
                    REPORTER_ASSERT(reporter, !dropShadow(1.f, invalid, 1.f, 1.f, crop));
                }
            }
            for (const SkRect& invalid : kInvalidRects) {
                REPORTER_ASSERT(reporter, !dropShadow(1.f, 1.f, 1.f, 1.f, invalid));
            }
        }

        // Magnifier: an optional crop of the input, which is then magnified (or returned as-is
        // when zoomAmount <= 1).
        for (float zoomAmount : {2.f, 1.f, 0.5f}) {
            skiatest::ReporterContext zoomContext(reporter,
                                                  SkStringPrintf("zoomAmount=%g", zoomAmount));
            auto magnifier = [&](const SkImageFilters::CropRect& crop) {
                return SkImageFilters::Magnifier(
                        kValidRect, zoomAmount, /*inset=*/1.f, SkFilterMode::kLinear, input, crop);
            };
            REPORTER_ASSERT(reporter, magnifier(kValidRect));
            for (const SkRect& invalid : kInvalidRects) {
                REPORTER_ASSERT(reporter, !magnifier(invalid));
            }
        }
    }
}

DEF_TEST(ImageFilter_DrawExtremeMatrixTransform_DoesNotAssert, reporter) {
    // Found by fuzzing
    SkPaint p;
    p.setDither(true);
    p.setColor(SkColorSetARGB(255, 1, 255, 255));
    p.setStyle(SkPaint::Style::kFill_Style);

    SkRRect rr = SkRRect::MakeRectXY({5, 10, 15, 20}, 2, 2);

    sk_sp<SkImageFilter> ifs[4];
    ifs[0] = nullptr;
    ifs[1] = SkImageFilters::Blur(SkBits2Float(0xe0e0e0e), SkBits2Float(0x10108000), nullptr);
    SkSamplingOptions sampling(SkFilterMode::kLinear, SkMipmapMode::kLinear);
    SkMatrix matrix = SkMatrix::MakeAll(SkBits2Float(0xfdfe0200),
                                        SkBits2Float(0xfdfdfdfd),
                                        SkBits2Float(0x2a0202fe),
                                        SkBits2Float(0x2020202),
                                        SkBits2Float(0x2020202),
                                        SkBits2Float(0x20200202),
                                        SkBits2Float(0x2fab0024),
                                        SkBits2Float(0x8),
                                        SkBits2Float(0x0));
    ifs[2] = SkImageFilters::MatrixTransform(matrix, sampling, nullptr);
    ifs[3] = SkImageFilters::Shader(nullptr);
    auto merged = SkImageFilters::Merge(ifs, 4, nullptr);
    p.setImageFilter(merged);

    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(128, 160));
    surface->getCanvas()->clear(SK_ColorWHITE);
    surface->getCanvas()->drawRRect(rr, p);
}

DEF_TEST(ImageFilter_UnboundedInputMagnifier_EdgeLeak, reporter) {
    // Create an image filter graph that starts with unbounded/infinite input
    // (in this case a solid-color magenta shader) and ends with a magnifier
    // with a lens bounds that will be larger than the layer we draw to.

    sk_sp<SkImageFilter> infiniteInput = SkImageFilters::Shader(SkShaders::Color(SK_ColorMAGENTA));
    sk_sp<SkImageFilter> magnifier = SkImageFilters::Magnifier(
            SkRect::MakeWH(100, 100), /*zoomAmount=*/2.5f, /*inset=*/2.f,
            SkFilterMode::kLinear, std::move(infiniteInput));

    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(120, 120));
    SkCanvas* canvas = surface->getCanvas();

    canvas->clear(SK_ColorBLACK);

    canvas->clipRect(SkRect::MakeWH(40, 100)); // small enough that zoom center is not visible

    SkPaint paint;
    paint.setImageFilter(std::move(magnifier));
    canvas->saveLayer(nullptr, &paint);

    // Contents are irrelevant given they will be overwritten by infiniteInput
    canvas->clear(SK_ColorGREEN);
    canvas->restore();
    canvas->restore();

    SkBitmap bm;
    bm.allocPixels(surface->imageInfo());
    REPORTER_ASSERT(reporter, surface->readPixels(bm.pixmap(), 0, 0), "Unable to read pixels");

    // When the edge leaking bug manifested, the transparent black padding pixels around the
    // reduced visible input would get sampled and fill in the right edge of the clipped zoom.
    // This would appear as black in the final rendering instead of solid magenta.
    bool leaked = false;
    for (int y = 10; y < 90; ++y) {
        for (int x = 35; x < 40; ++x) {
            SkColor c = bm.getColor(x, y);
            // Any pixel with significantly more red than green/blue, or significantly
            // less green than red/blue, came from the magenta scratch texture.
            if (c != SK_ColorMAGENTA) {
                leaked = true;
                break;
            }
        }
    }

    REPORTER_ASSERT(reporter, !leaked, "Edge padding leaked by magnifier");
}

// Regression test for b/581351467: ensures large images stay within bounds on blur.
DEF_TEST(ImageFilter_Float32RoundedSubsetBlur_StaysInBounds, reporter) {
    constexpr int kHeight = (1 << 24) + 3;  // 16,777,219 -> rounds up to 16,777,220.0f in float32
    constexpr int kWidth = 1;
    const SkImageInfo imgInfo = SkImageInfo::MakeN32Premul(kWidth, kHeight);
    const size_t rowBytes = imgInfo.minRowBytes();
    const size_t imgBytes = imgInfo.computeByteSize(rowBytes);

    // Create data on the heap with a transparent row at the bottom of the image, followed by
    // 0xFF bytes past the end of the image that would be interpreted as white pixels.
    sk_sp<SkData> data = SkData::MakeUninitialized(imgBytes + rowBytes);
    auto* bytes = static_cast<uint8_t*>(data->writable_data());
    std::memset(bytes + imgBytes - rowBytes, 0, rowBytes);
    std::memset(bytes + imgBytes, 255, rowBytes);

    // Draw the bottom 2-row slice of the float32-rounded height with a blur.
    constexpr int kSliceHeight = 2;  // 1 in-bounds row + 1 row past kHeight
    sk_sp<SkImage> image = SkImages::RasterFromData(imgInfo, std::move(data), rowBytes);
    const float roundedHeight = static_cast<float>(kHeight);
    SkRect srcRect = SkRect::MakeXYWH(0.f, roundedHeight - kSliceHeight, kWidth, kSliceHeight);
    SkRect dstRect = SkRect::MakeWH(kWidth, kSliceHeight);
    SkPaint paint;
    paint.setImageFilter(SkImageFilters::Blur(
            1.0f, 0.0f, SkImageFilters::Image(std::move(image), srcRect, dstRect, {})));
    SkBitmap dst;
    dst.allocPixels(SkImageInfo::MakeN32Premul(kWidth, kSliceHeight));
    dst.eraseColor(SK_ColorTRANSPARENT);
    SkCanvas(dst).drawRect(dstRect, paint);

    // Verify that the bottom pixel is not influenced by the heap data following the image.
    REPORTER_ASSERT(reporter, dst.getColor(0, kSliceHeight - 1) == SK_ColorTRANSPARENT);
}

namespace {

using CreateSurfaceProc = std::function<sk_sp<SkSurface>(const SkImageInfo&)>;
using FlushAndSubmitProc = std::function<void()>;

// Fill the scratch texture pool with green 128x128 textures. Approximate-fit textures created
// afterwards (e.g., 73x73 binned up to 128x128) are then likely to reuse one of them, leaving green
// in the texels outside of the region that was actually written.
void seed_green_scratch_textures(const CreateSurfaceProc& createSurface,
                                 const FlushAndSubmitProc& flushAndSubmit) {
    const SkImageInfo ii = SkImageInfo::MakeN32Premul(128, 128);

    std::vector<sk_sp<SkSurface>> seeds(8);
    for (int i = 0; i < 8; ++i) {
        seeds[i] = createSurface(ii);
        if (!seeds[i]) {
            continue;
        }
        seeds[i]->getCanvas()->clear(SK_ColorGREEN);
    }

    flushAndSubmit();  // ensure the green is written to all the textures
    seeds.clear();     // return the textures to the scratch pool
    flushAndSubmit();
}

// The source content of the mipmap tests is white, so every correctly filtered pixel is a shade of
// gray (r==g==b) over the black background. Any pixel whose green channel exceeds its red/blue
// channels has absorbed green data from a scratch texture.
void check_for_green(skiatest::Reporter* reporter, SkSurface* surface) {
    SkBitmap readback;
    readback.allocPixels(surface->imageInfo());
    if (!surface->readPixels(readback, 0, 0)) {
        ERRORF(reporter, "Read pixels failed");
        return;
    }

    static constexpr int kTolerance = 2;
    int numCorrupted = 0;
    int maxExcess = 0;
    for (int y = 0; y < readback.height(); ++y) {
        for (int x = 0; x < readback.width(); ++x) {
            SkColor c = readback.getColor(x, y);
            int r = SkColorGetR(c), g = SkColorGetG(c), b = SkColorGetB(c);
            int excess = std::max(g - r, g - b);
            if (excess > kTolerance) {
                ++numCorrupted;
                maxExcess = std::max(maxExcess, excess);
            }
        }
    }
    REPORTER_ASSERT(reporter, numCorrupted == 0,
                    "%d pixels corrupted (max excess %d)",
                    numCorrupted,
                    maxExcess);
}

// This test tries to get image filtering to use mipmapping and, combined with scratch
// texture reuse, allow data from a scratch texture to be absorbed into the filtered result.
[[maybe_unused]] void test_mipmap(skiatest::Reporter* reporter,
                                  const CreateSurfaceProc& createSurface,
                                  const FlushAndSubmitProc& flushAndSubmit) {
    sk_sp<SkSurface> finalSurface = createSurface(SkImageInfo::MakeN32Premul(128, 128));

    // Create a bunch of, appropriately sized, scratch textures that could be reused in
    // the image filtering process.
    seed_green_scratch_textures(createSurface, flushAndSubmit);

    // Create the input image filter (solid white). The 73x73 dimensions will be binned
    // to 128x128.
    sk_sp<SkImageFilter> input;
    {
        const SkImageInfo tmpII = SkImageInfo::MakeN32Premul(73, 73);
        sk_sp<SkSurface> tmp = createSurface(tmpII);
        SkCanvas* canvas = tmp->getCanvas();
        canvas->clear(SK_ColorWHITE);
        input = SkImageFilters::Image(tmp->makeImageSnapshot(), {});
    }

    sk_sp<SkImageFilter> innerBlur = SkImageFilters::Blur(2, 2, SkTileMode::kDecal, input);

    sk_sp<SkImageFilter> matrix = SkImageFilters::MatrixTransform(
            SkMatrix::Scale(0.25, 0.25), {SkFilterMode::kLinear, SkMipmapMode::kLinear}, innerBlur);

    sk_sp<SkImageFilter> outerBlur = SkImageFilters::Blur(2, 2, SkTileMode::kDecal, matrix);

    SkPaint p;
    p.setImageFilter(outerBlur);

    SkCanvas* finalCanvas = finalSurface->getCanvas();
    finalCanvas->drawRect(SkRect::MakeWH(128, 128), p);

    check_for_green(reporter, finalSurface.get());
}

using MakeWithFilterProc = std::function<sk_sp<SkImage>(sk_sp<SkImage> src,
                                                        const SkImageFilter* filter,
                                                        const SkIRect& subset,
                                                        const SkIRect& clipBounds,
                                                        SkIRect* outSubset,
                                                        SkIPoint* offset)>;

// SkImages::MakeWithFilter() returns its result via SkSpecialImage::asImage(). On Ganesh, that
// image wraps an exactified proxy whose texels outside of 'outSubset' were never written. Feeding
// that image back into SkImageFilters::Image() (correctly using 'outSubset' as the src rect)
// creates a special image over an already exact-fit proxy. Mipmapped sampling of that special
// image must still not absorb the unwritten texels.
[[maybe_unused]] void test_make_with_filter_mipmap(skiatest::Reporter* reporter,
                                                   const CreateSurfaceProc& createSurface,
                                                   const FlushAndSubmitProc& flushAndSubmit,
                                                   const MakeWithFilterProc& makeWithFilter) {
    sk_sp<SkSurface> finalSurface = createSurface(SkImageInfo::MakeN32Premul(128, 128));

    seed_green_scratch_textures(createSurface, flushAndSubmit);

    // A solid white, exact-fit, source image
    sk_sp<SkImage> src;
    {
        sk_sp<SkSurface> tmp = createSurface(SkImageInfo::MakeN32Premul(73, 73));
        tmp->getCanvas()->clear(SK_ColorWHITE);
        src = tmp->makeImageSnapshot();
    }

    // The filter's 73x73 result will be rendered into a texture binned to 128x128
    sk_sp<SkImageFilter> blur = SkImageFilters::Blur(2, 2, SkTileMode::kDecal, nullptr);
    SkIRect outSubset;
    SkIPoint offset;
    sk_sp<SkImage> filtered =
            makeWithFilter(src, blur.get(), src->bounds(), src->bounds(), &outSubset, &offset);
    if (!filtered) {
        ERRORF(reporter, "MakeWithFilter failed");
        return;
    }

    sk_sp<SkImageFilter> input = SkImageFilters::Image(
            filtered,
            SkRect::Make(outSubset),
            SkRect::MakeWH(outSubset.width(), outSubset.height()),
            SkSamplingOptions(SkFilterMode::kLinear));

    sk_sp<SkImageFilter> matrix = SkImageFilters::MatrixTransform(
            SkMatrix::Scale(0.25f, 0.25f), {SkFilterMode::kLinear, SkMipmapMode::kLinear}, input);

    sk_sp<SkImageFilter> outerBlur = SkImageFilters::Blur(2, 2, SkTileMode::kDecal, matrix);

    SkPaint p;
    p.setImageFilter(outerBlur);

    finalSurface->getCanvas()->drawRect(SkRect::MakeWH(128, 128), p);

    check_for_green(reporter, finalSurface.get());
}

using MakeTextureImageProc = std::function<sk_sp<SkImage>(sk_sp<SkImage>)>;

// The flip side of the tests above: when an image filter samples an image whose subset covers its
// entire, exact-fit, backing store, mipmapping is safe and should still be used. This is checked
// for both the SkDevice::drawSpecial() and SkSpecialImage::asShader() code paths.
//
// The source image has vertical stripes with a period of 4 texels (3 white columns followed by 1
// black column). When it is downscaled by 4x, each destination pixel center maps to the boundary
// between two white source columns. So, bilinear sampling of the base level stays white, while
// mipmapped sampling averages each period into ~75% gray.
[[maybe_unused]] void test_mipmap_exact_fit(skiatest::Reporter* reporter,
                                            const CreateSurfaceProc& createSurface,
                                            const MakeTextureImageProc& makeTextureImage) {
    static constexpr int kSrcSize = 128;
    static constexpr int kDstSize = kSrcSize / 4;

    SkBitmap stripes;
    stripes.allocPixels(SkImageInfo::MakeN32Premul(kSrcSize, kSrcSize));
    stripes.eraseColor(SK_ColorWHITE);
    for (int x = 3; x < kSrcSize; x += 4) {
        stripes.erase(SK_ColorBLACK, SkIRect::MakeXYWH(x, 0, 1, kSrcSize));
    }
    stripes.setImmutable();

    sk_sp<SkImage> src = makeTextureImage(stripes.asImage());
    if (!src) {
        ERRORF(reporter, "Could not create texture image");
        return;
    }

    // The full image is used as the src rect so the resulting special image is exact-fit
    sk_sp<SkImageFilter> image = SkImageFilters::Image(src,
                                                       SkRect::Make(src->bounds()),
                                                       SkRect::MakeWH(kDstSize, kDstSize),
                                                       {SkFilterMode::kLinear,
                                                        SkMipmapMode::kLinear});

    struct {
        const char* fName;
        sk_sp<SkImageFilter> fFilter;
        SkIRect fCheckBounds;
    } kCases[] = {
        // The downscaled image is drawn directly with drawSpecial(). Avoid the outermost pixels.
        {"drawSpecial", image, SkIRect::MakeWH(kDstSize, kDstSize).makeInset(2, 2)},
        // The downscaled image is sampled by the blur via asShader(). Avoid the pixels that are
        // affected by the blur's decal edges.
        {"asShader",
         SkImageFilters::Blur(2, 2, SkTileMode::kDecal, image),
         SkIRect::MakeWH(kDstSize, kDstSize).makeInset(8, 8)},
    };

    for (const auto& c : kCases) {
        skiatest::ReporterContext ctx(reporter, c.fName);

        sk_sp<SkSurface> surface = createSurface(SkImageInfo::MakeN32Premul(64, 64));
        if (!surface) {
            ERRORF(reporter, "Could not create surface");
            return;
        }

        SkCanvas* canvas = surface->getCanvas();
        canvas->clear(SK_ColorBLACK);

        SkPaint p;
        p.setImageFilter(c.fFilter);
        canvas->drawRect(SkRect::MakeWH(64, 64), p);

        SkBitmap readback;
        readback.allocPixels(surface->imageInfo());
        if (!surface->readPixels(readback, 0, 0)) {
            ERRORF(reporter, "Read pixels failed");
            return;
        }

        // Without mipmapping, the pixels would be (nearly) white. With mipmapping they should be
        // ~75% gray (191).
        static constexpr int kMinMipmapped = 160;
        static constexpr int kMaxMipmapped = 220;
        int numNotMipmapped = 0;
        int minValue = 255, maxValue = 0;
        for (int y = c.fCheckBounds.fTop; y < c.fCheckBounds.fBottom; ++y) {
            for (int x = c.fCheckBounds.fLeft; x < c.fCheckBounds.fRight; ++x) {
                int r = SkColorGetR(readback.getColor(x, y));
                minValue = std::min(minValue, r);
                maxValue = std::max(maxValue, r);
                if (r < kMinMipmapped || r > kMaxMipmapped) {
                    ++numNotMipmapped;
                }
            }
        }
        REPORTER_ASSERT(reporter, numNotMipmapped == 0,
                        "%d pixels not mipmapped (range [%d, %d])",
                        numNotMipmapped,
                        minValue,
                        maxValue);
    }
}

}  // anonymous namespace

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMipmap_Ganesh,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNextRelease) {
    GrDirectContext* dContext = ctxInfo.directContext();

    test_mipmap(reporter,
                [dContext](const SkImageInfo& ii) -> sk_sp<SkSurface> {
                    return SkSurfaces::RenderTarget(
                            dContext, skgpu::Budgeted::kYes, ii, 0, kTestSurfaceOrigin, nullptr);
                },
                [dContext]() { dContext->flushAndSubmit(GrSyncCpu::kYes); });
}

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMipmap_MakeWithFilter_Ganesh,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNextRelease) {
    GrDirectContext* dContext = ctxInfo.directContext();

    test_make_with_filter_mipmap(
            reporter,
            [dContext](const SkImageInfo& ii) -> sk_sp<SkSurface> {
                return SkSurfaces::RenderTarget(
                        dContext, skgpu::Budgeted::kYes, ii, 0, kTestSurfaceOrigin, nullptr);
            },
            [dContext]() { dContext->flushAndSubmit(GrSyncCpu::kYes); },
            [dContext](sk_sp<SkImage> src,
                       const SkImageFilter* filter,
                       const SkIRect& subset,
                       const SkIRect& clipBounds,
                       SkIRect* outSubset,
                       SkIPoint* offset) {
                return SkImages::MakeWithFilter(
                        dContext, std::move(src), filter, subset, clipBounds, outSubset, offset);
            });
}

DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMipmap_ExactFit_Ganesh,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNextRelease) {
    GrDirectContext* dContext = ctxInfo.directContext();

    test_mipmap_exact_fit(
            reporter,
            [dContext](const SkImageInfo& ii) -> sk_sp<SkSurface> {
                return SkSurfaces::RenderTarget(
                        dContext, skgpu::Budgeted::kYes, ii, 0, kTestSurfaceOrigin, nullptr);
            },
            [dContext](sk_sp<SkImage> img) {
                // Ganesh generates the mipmaps on demand, so start w/ a non-mipmapped texture
                return SkImages::TextureFromImage(dContext, img, skgpu::Mipmapped::kNo);
            });
}

// Special images frequently share a single proxy (e.g., via makeSubset() or makePixelOutset()) and
// any use that goes through SkSpecialImage::asImage() or Device::drawSpecial() exactifies that
// shared proxy. A later special image wrapping the same proxy then sees an exact-fit proxy even
// though the texels outside of its subset were never written. Mipmapped sampling of that later
// special image must still not absorb those texels. This is Ganesh-only since exactification is a
// Ganesh concept.
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterMipmap_SharedExactifiedProxy_Ganesh,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNextRelease) {
    GrDirectContext* dContext = ctxInfo.directContext();
    GrRecordingContext* rContext = dContext;

    auto createSurface = [dContext](const SkImageInfo& ii) -> sk_sp<SkSurface> {
        return SkSurfaces::RenderTarget(
                dContext, skgpu::Budgeted::kYes, ii, 0, kTestSurfaceOrigin, nullptr);
    };

    sk_sp<SkSurface> finalSurface = createSurface(SkImageInfo::MakeN32Premul(32, 32));
    sk_sp<SkSurface> earlierSurface = createSurface(SkImageInfo::MakeN32Premul(32, 32));
    if (!finalSurface || !earlierSurface) {
        ERRORF(reporter, "Could not create surfaces");
        return;
    }

    seed_green_scratch_textures(createSurface,
                                [dContext]() { dContext->flushAndSubmit(GrSyncCpu::kYes); });

    // A solid white special image whose 73x73 approx-fit backing store is binned to 128x128
    sk_sp<SkDevice> device =
            rContext->priv().createDevice(skgpu::Budgeted::kYes,
                                          SkImageInfo::MakeN32Premul(73, 73),
                                          SkBackingFit::kApprox,
                                          /*sampleCount=*/1,
                                          skgpu::Mipmapped::kNo,
                                          skgpu::Protected::kNo,
                                          kTestSurfaceOrigin,
                                          /*props=*/{},
                                          skgpu::ganesh::Device::InitContents::kUninit);
    if (!device) {
        ERRORF(reporter, "Could not create device");
        return;
    }

    // Fill the device with white via an image draw. A solid color draw would be converted into a
    // clear, and Ganesh allows clears of the logical bounds to overflow into the approx-fit
    // padding, which would overwrite the green we're trying to detect.
    SkBitmap whiteBM;
    whiteBM.allocPixels(SkImageInfo::MakeN32Premul(73, 73));
    whiteBM.eraseColor(SK_ColorWHITE);
    SkPaint srcPaint;
    srcPaint.setBlendMode(SkBlendMode::kSrc);
    device->drawImageRect(whiteBM.asImage().get(),
                          /*src=*/nullptr,
                          SkRect::MakeWH(73, 73),
                          SkSamplingOptions(),
                          srcPaint,
                          SkCanvas::kFast_SrcRectConstraint);

    sk_sp<SkSpecialImage> special = device->snapSpecial(SkIRect::MakeWH(73, 73));
    if (!special) {
        ERRORF(reporter, "Could not snap special image");
        return;
    }
    REPORTER_ASSERT(reporter, !special->isExactFit());

    // An earlier draw of the special image exactifies the shared proxy
    special->draw(earlierSurface->getCanvas(), 0, 0);

    // A second special image over the same, now exactified, proxy. Its subset still doesn't cover
    // the entire backing store.
    sk_sp<SkSpecialImage> sibling = special->makeSubset(SkIRect::MakeWH(73, 73));
    REPORTER_ASSERT(reporter, !sibling->isExactFit());

    // Downscale by 4x so that mip level 2 would be sampled. The strict subset constraint clamps the
    // base level sampling to the white subset, so the only way for green to reach the final result
    // is through a mip chain built from the entire backing store.
    SkPaint p;
    p.setShader(sibling->asShader(SkTileMode::kClamp,
                                  {SkFilterMode::kLinear, SkMipmapMode::kLinear},
                                  SkMatrix::Scale(0.25f, 0.25f),
                                  /*strict=*/true));
    p.setBlendMode(SkBlendMode::kSrc);

    SkCanvas* finalCanvas = finalSurface->getCanvas();
    finalCanvas->clear(SK_ColorBLACK);
    finalCanvas->drawPaint(p);

    check_for_green(reporter, finalSurface.get());
}
#endif // SK_GANESH

// SkBitmapDevice allocates filtered layers as N32, so a filtered layer on an F16 raster canvas is
// N32 whether the filter comes from the layer paint or from SaveLayerRec::fFilters
DEF_TEST(ImageFilterF16RasterFilteredLayerIsN32, reporter) {
    sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::Make(
            16, 16, kRGBA_F16_SkColorType, kPremul_SkAlphaType, SkColorSpace::MakeSRGB()));
    SkCanvas* canvas = surface->getCanvas();
    sk_sp<SkImageFilter> blur = SkImageFilters::Blur(2, 2, nullptr);

    canvas->saveLayer(/*bounds=*/nullptr, /*paint=*/nullptr);
    SkColorType plainLayerCT = SkCanvasPriv::TopDevice(canvas)->imageInfo().colorType();
    canvas->restore();
    REPORTER_ASSERT(
            reporter, plainLayerCT == kRGBA_F16_SkColorType, "unfiltered layer: %d", plainLayerCT);

    SkPaint filterPaint;
    filterPaint.setImageFilter(blur);
    canvas->saveLayer(SkCanvas::SaveLayerRec(/*bounds=*/nullptr, &filterPaint));
    SkColorType paintLayerCT = SkCanvasPriv::TopDevice(canvas)->imageInfo().colorType();
    canvas->restore();
    REPORTER_ASSERT(
            reporter, paintLayerCT == kN32_SkColorType, "paint filter layer: %d", paintLayerCT);

    canvas->saveLayer(SkCanvasPriv::ScaledBackdropLayer(/*bounds=*/nullptr,
                                                        /*paint=*/nullptr,
                                                        /*backdrop=*/nullptr,
                                                        /*backdropScale=*/1.f,
                                                        /*saveLayerFlags=*/0,
                                                        SkCanvas::FilterSpan{&blur, 1}));
    SkColorType spanLayerCT = SkCanvasPriv::TopDevice(canvas)->imageInfo().colorType();
    canvas->restore();
    REPORTER_ASSERT(
            reporter, spanLayerCT == kN32_SkColorType, "filter span layer: %d", spanLayerCT);
}

#if defined(SK_GANESH) || defined(SK_GRAPHITE)
namespace {

using MakeF16SurfaceFn =
        std::function<sk_sp<SkSurface>(int, int, const SkSurfaceProps&, skgpu::Budgeted)>;

SkImageInfo make_f16_info(int w, int h) {
    return SkImageInfo::Make(
            w, h, kRGBA_F16_SkColorType, kPremul_SkAlphaType, SkColorSpace::MakeSRGB());
}

void check_all_finite_f16(skiatest::Reporter* reporter, SkSurface* surface) {
    const int w = surface->width();
    const int h = surface->height();
    std::vector<uint16_t> pixels(static_cast<size_t>(w) * h * 4, 0u);
    REPORTER_ASSERT(reporter, surface->readPixels(make_f16_info(w, h), pixels.data(), w * 8, 0, 0));
    REPORTER_ASSERT(reporter, std::all_of(pixels.begin(), pixels.end(), [](uint16_t ch) {
                        return (ch & 0x7c00u) != 0x7c00u;
                    }));
}

void check_filtered_rect_finite(skiatest::Reporter* reporter,
                                SkSurface* dst,
                                sk_sp<SkImageFilter> filter,
                                const SkRect& drawRect) {
    dst->getCanvas()->clear(SkColors::kTransparent);
    SkPaint paint;
    paint.setColor4f(SkColors::kGreen, nullptr);
    paint.setImageFilter(std::move(filter));
    dst->getCanvas()->drawRect(drawRect, paint);
    check_all_finite_f16(reporter, dst);
}

// Populate the GPU scratch texture cache with NaN-filled float16 textures so subsequent
// approximate-fit filter allocations reuse textures containing stale NaNs.
void seed_nan_scratch_textures(const MakeF16SurfaceFn& makeSurface,
                               const std::function<void()>& flush) {
    SkSurfaceProps defaultProps;
    std::vector<sk_sp<SkSurface>> surfaces;
    for (SkISize sz : {SkISize{16, 16}, {16, 32}, {32, 16}, {32, 32}}) {
        std::vector<uint16_t> nanHalfs(static_cast<size_t>(sz.width()) * sz.height() * 4u, 0x7e5au);
        SkPixmap pm(make_f16_info(sz.width(), sz.height()), nanHalfs.data(), sz.width() * 8u);
        for (int copy = 0; copy < 4; ++copy) {
            if (auto s = makeSurface(
                        sz.width(), sz.height(), defaultProps, skgpu::Budgeted::kYes)) {
                s->writePixels(pm, 0, 0);
                surfaces.push_back(std::move(s));
            }
        }
    }
    surfaces.clear();
    flush();
}

void test_scratch_nan_blurs(skiatest::Reporter* reporter,
                            const MakeF16SurfaceFn& makeSurface,
                            const std::function<void()>& flush) {
    SkSurfaceProps dmsaaProps(SkSurfaceProps::kDynamicMSAA_Flag, kUnknown_SkPixelGeometry);
    REPORTER_ASSERT(reporter,
                    (dmsaaProps.disableDMSAA().flags() & SkSurfaceProps::kDynamicMSAA_Flag) == 0);

    sk_sp<SkSurface> dst = makeSurface(24, 24, dmsaaProps, skgpu::Budgeted::kNo);
    if (!dst) {
        return;
    }

    seed_nan_scratch_textures(makeSurface, flush);
    check_filtered_rect_finite(reporter,
                               dst.get(),
                               SkImageFilters::Blur(1.5f, 1.5f, SkTileMode::kDecal, nullptr),
                               SkRect::MakeWH(2.f, 2.f));

    seed_nan_scratch_textures(makeSurface, flush);
    check_filtered_rect_finite(reporter,
                               dst.get(),
                               SkImageFilters::Blur(3.f, 3.f, SkTileMode::kDecal, nullptr),
                               SkRect::MakeWH(2.f, 2.f));

    const SkPoint pts[2] = {{0.f, 0.f}, {24.f, 24.f}};
    const SkColor4f colors[2] = {SkColors::kRed, SkColors::kBlue};
    sk_sp<SkShader> grad = SkShaders::LinearGradient(pts, {{colors, {}, SkTileMode::kClamp}, {}});
    const SkRect fullRect = SkRect::MakeWH(24.f, 24.f);
    sk_sp<SkImageFilter> croppedShader = SkImageFilters::Crop(
            fullRect,
            SkTileMode::kDecal,
            SkImageFilters::Shader(std::move(grad), SkImageFilters::Dither::kYes));

    seed_nan_scratch_textures(makeSurface, flush);
    check_filtered_rect_finite(
            reporter,
            dst.get(),
            SkImageFilters::Blur(8.f, 8.f, SkTileMode::kDecal, std::move(croppedShader)),
            fullRect);
}

#if !defined(SK_LEGACY_SHADER_BLUR_1D_BOUNDS)
void test_cropped_subrect_1d_blur(skiatest::Reporter* reporter,
                                  const MakeF16SurfaceFn& makeSurface) {
    constexpr int kFullW = 256, kSubW = 200, kH = 300;
    SkSurfaceProps defaultProps;
    sk_sp<SkSurface> backing = makeSurface(kFullW, kH, defaultProps, skgpu::Budgeted::kNo);
    sk_sp<SkSurface> dst = makeSurface(kSubW, kH, defaultProps, skgpu::Budgeted::kNo);
    if (!backing || !dst) {
        return;
    }

    std::vector<uint16_t> nanFill(static_cast<size_t>(kFullW) * kH * 4u, 0x7e5au);
    backing->writePixels(SkPixmap(make_f16_info(kFullW, kH), nanFill.data(), kFullW * 8u), 0, 0);

    const SkRect subRect = SkRect::MakeWH(kSubW, kH);
    SkPaint redSrc;
    redSrc.setColor4f(SkColors::kRed, nullptr);
    redSrc.setBlendMode(SkBlendMode::kSrc);
    backing->getCanvas()->drawRect(subRect, redSrc);

    sk_sp<SkImageFilter> subImg = SkImageFilters::Image(
            backing->makeImageSnapshot(), subRect, subRect, SkSamplingOptions());
    check_filtered_rect_finite(
            reporter,
            dst.get(),
            SkImageFilters::Blur(
                    0.f,
                    4.f,
                    SkTileMode::kRepeat,
                    SkImageFilters::Crop(subRect, SkTileMode::kRepeat, std::move(subImg))),
            subRect);
}
#endif

// Verify that blur image filters over float16 surfaces do not preserve stale NaNs from recycled
// scratch textures under DMSAA or sample out-of-bounds texels during cropped 1D linear blur passes.
void test_float16_blur_finite_pixels(skiatest::Reporter* reporter,
                                     const MakeF16SurfaceFn& makeSurface,
                                     const std::function<void()>& flush) {
    if (!makeSurface(16, 16, SkSurfaceProps{}, skgpu::Budgeted::kNo)) {
        return;
    }
    test_scratch_nan_blurs(reporter, makeSurface, flush);
#if !defined(SK_LEGACY_SHADER_BLUR_1D_BOUNDS)
    test_cropped_subrect_1d_blur(reporter, makeSurface);
#endif
}

}  // namespace
#endif  // defined(SK_GANESH) || defined(SK_GRAPHITE)

#if defined(SK_GANESH)
DEF_GANESH_TEST_FOR_RENDERING_CONTEXTS(ImageFilterBlurFloat16Finite_Ganesh,
                                       reporter,
                                       ctxInfo,
                                       CtsEnforcement::kNextRelease) {
    GrDirectContext* dContext = ctxInfo.directContext();
    if (dContext->supportsProtectedContent()) {
        return;
    }

    if (!dContext->colorTypeSupportedAsSurface(kRGBA_F16_SkColorType)) {
        return;
    }
    test_float16_blur_finite_pixels(
            reporter,
            [dContext](int w, int h, const SkSurfaceProps& props, skgpu::Budgeted budgeted) {
                return SkSurfaces::RenderTarget(dContext,
                                                budgeted,
                                                make_f16_info(w, h),
                                                /*sampleCount=*/1,
                                                kTestSurfaceOrigin,
                                                &props);
            },
            [dContext] { dContext->flushAndSubmit(GrSyncCpu::kYes); });
}
#endif  // SK_GANESH

#if defined(SK_GRAPHITE)
DEF_GRAPHITE_TEST_FOR_RENDERING_CONTEXTS(ImageFilterBlurFloat16Finite_Graphite,
                                         reporter,
                                         context,
                                         CtsEnforcement::kNextRelease) {
    if (context->supportsProtectedContent()) {
        return;
    }

    std::unique_ptr<skgpu::graphite::Recorder> recorder =
            context->makeRecorder(ToolUtils::CreateTestingRecorderOptions());
    test_float16_blur_finite_pixels(
            reporter,
            [r = recorder.get()](int w,
                                 int h,
                                 const SkSurfaceProps& props,
                                 skgpu::Budgeted budgeted) -> sk_sp<SkSurface> {
                return skgpu::graphite::Surface::Make(r,
                                                      make_f16_info(w, h),
                                                      "TestF16",
                                                      budgeted,
                                                      skgpu::Mipmapped::kNo,
                                                      SkBackingFit::kExact,
                                                      &props);
            },
            [&] {
                if (std::unique_ptr<skgpu::graphite::Recording> recording = recorder->snap()) {
                    context->insertRecording({recording.get()});
                    context->submit(skgpu::graphite::SyncToCpu::kYes);
                }
            });
}
#endif  // SK_GRAPHITE
