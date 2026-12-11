`SkImage::uniqueID()`, `SkImageGenerator::uniqueID()`, `SkPicture::uniqueID()`,
`SkBitmap::getGenerationID()`, and `SkPixelRef::getGenerationID()` now return `uint64_t` instead of
`uint32_t` to prevent ID wrap-around. The protected `SkImageGenerator` constructor and
`SkImageGenerator::kNeedNewImageUniqueID` have correspondingly been widened to `uint64_t` (any
non-zero `uniqueId` passed to `SkImageGenerator` must be even). In addition,
`SkTiledImageUtils::kNumImageKeyValues` has increased to accommodate full 64-bit image, bitmap, and
picture IDs, and `SkTiledImageUtils::GetImageKeyValues()` now has an overload accepting
`SkSpan<uint32_t, kNumImageKeyValues>`.
