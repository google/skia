`SkSurface::wait()` now has an overload that takes its semaphores as an `SkSpan` (without a
separate count), so buffer sizes are checked. The existing pointer-based overload is deprecated;
it remains available and behaves identically to the new `SkSpan` overload, but clients should
migrate to the `SkSpan` version. Note that calls passing a count and a C-style array still select
the pointer-based overload.
