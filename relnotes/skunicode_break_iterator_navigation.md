`SkBreakIterator` in `modules/skunicode/include/SkUnicode.h` adds pure virtual `last()`,
`previous()`, `preceding()`, `following()`, `isBoundary()`, and `kDone`, along with protected
O(n) `default*()` fallback helpers built on `first()`/`next()`. Custom `SkBreakIterator`
subclasses must implement the five methods (or delegate to `default*()`). `status()` now uses ICU
rule status numbering on every backend, named `SkBreakIterator::kLineSoft`/`kLineHard` and
`kWordNone` through `kWordIdeo`. The Apple, libgrapheme and client line iterators used to return
`SkUnicode::CodeUnitFlags` values (4, 8 or 12), so callers that test `status()` against
`kHardLineBreakBefore` or `kSoftLineBreakBefore` must compare with `kLineHard` or `kLineSoft`
instead.
The Apple word iterator now also returns the end of each word as a boundary, as ICU does.
