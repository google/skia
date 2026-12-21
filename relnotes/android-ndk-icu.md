On Android, the runtime ICU loader (GN `skia_use_runtime_icu = true` with `skia_use_icu = true`
and `skia_use_system_icu = false`, and Bazel `//modules/skunicode:skunicode_icu` on Android) now
loads the public NDK `libicu.so` (Android API 31+, unversioned C symbols) first, before falling
back to `libicuuc.so` for platform builds. Previously it only looked for `libicuuc.so`, which
linker namespaces hide from apps on Android 7+. As before, `SkUnicodes::ICU::Make()` returns
`nullptr` if no compatible ICU library can be loaded. In GN, `skia_use_system_icu = true` on
Android now links `libicu.so` (requiring `ndk_api >= 31`) instead of `libicuuc.so`.
