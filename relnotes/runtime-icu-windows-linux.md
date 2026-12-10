The GN runtime system ICU loader (`skia_use_runtime_icu = true`, with `skia_use_icu = true` and
`skia_use_system_icu = false` in official builds) now works on Windows and on Linux hosts without
ICU development packages, avoiding bundled ICU code and `icudtl.dat`. On Windows,
`SkUnicodes::ICU::Make()` loads `icu.dll` (Windows 10 1903+) or falls back to `icuuc.dll`
(Windows 10 1703+) from System32 via `LoadLibraryExW(LOAD_LIBRARY_SEARCH_SYSTEM32)`. On Linux, it
tries `libicuuc.so` and then probes versioned SONAMEs `libicuuc.so.100` down to `libicuuc.so.44`
(newest first), so systems without `libicu-dev` / `libicu-devel` work. As before,
`SkUnicodes::ICU::Make()` returns `nullptr` if no compatible system ICU library can be loaded.
Bazel still enables runtime ICU on Android only.
