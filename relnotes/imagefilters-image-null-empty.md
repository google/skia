`SkImageFilters::Image(sk_sp<SkImage>, const SkSamplingOptions&)` now returns
`SkImageFilters::Empty()` instead of `nullptr` when passed a null `SkImage`, matching its
documentation and the main 4-argument `SkImageFilters::Image(image, srcRect, dstRect, sampling)`
factory.
