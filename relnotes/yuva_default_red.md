`SkYUVAPixmapInfo::DefaultColorTypeForDataType()` now unconditionally returns
`kR8_unorm_SkColorType`, `kR16_unorm_SkColorType`, and `kR16_float_SkColorType` for
single-channel planes instead of `kGray_8_SkColorType`, `kA16_unorm_SkColorType`, and
`kA16_float_SkColorType`. The legacy fallback branch and the `SK_YUVA_DEFAULT_RED` build flag
have been removed.
