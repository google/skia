---
title: 'SkParagraph and SkUnicode - Text Layout'
linkTitle: 'SkParagraph and SkUnicode - Text Layout'

weight: 30
---

SkParagraph is Skia's multi-style, multi-line text layout module. It takes UTF-8
text with styles, breaks it into lines, shapes it, resolves fonts (including
font fallback), handles bidirectional text, and paints the result to an
`SkCanvas`. It also answers layout queries: line metrics, glyph positions, hit
testing and selection rectangles.

SkUnicode is the Unicode services module that SkParagraph depends on. It
provides grapheme, word and line break iterators, bidi levels and character
properties. SkUnicode has several interchangeable backends, so a client can
choose between bundled ICU, the system ICU, platform APIs, or a smaller library.

## How the pieces fit together

To lay out a paragraph you need three objects:

  * an `SkFontMgr`, which finds typefaces by family name and finds a fallback
    typeface for a character;
  * an `SkUnicode`, created from one of the backend factories below;
  * a `skia::textlayout::FontCollection`, which owns the font managers and
    caches font resolution results.

SkParagraph uses SkShaper with HarfBuzz for shaping, so a GN build needs
`skia_use_harfbuzz = true` (the default).

The code below lays out a mixed-script, mixed-direction paragraph and paints it
to a raster surface:

```cpp
#include "include/core/SkCanvas.h"
#include "include/core/SkFontMgr.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skparagraph/include/ParagraphBuilder.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextStyle.h"
#include "modules/skunicode/include/SkUnicode.h"

using namespace skia::textlayout;

void draw_paragraph(SkCanvas* canvas,
                    sk_sp<SkFontMgr> fontMgr,      // e.g. SkFontMgr_New_CoreText(nullptr)
                    sk_sp<SkUnicode> unicode) {    // e.g. SkUnicodes::Apple::Make()
    if (!fontMgr || !unicode) {
        return;  // See "Common problems" below
    }
    auto fontCollection = sk_make_sp<FontCollection>();
    fontCollection->setDefaultFontManager(fontMgr);

    TextStyle textStyle;
    textStyle.setColor(SK_ColorBLACK);
    textStyle.setFontSize(20);
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextStyle(textStyle);

    auto builder = ParagraphBuilder::make(paragraphStyle, fontCollection, unicode);
    builder->addText("Hello, Русский, עברית, العربية, 中文, 日本語.");
    std::unique_ptr<Paragraph> paragraph = builder->Build();

    paragraph->layout(/*width=*/380);
    paragraph->paint(canvas, 10, 10);
}
```

A complete, buildable version of this program that picks the system font
manager and the SkUnicode backend per OS is in
[`example/external_client/src/paragraph_system_fonts.cpp`](https://skia.googlesource.com/skia/+/main/example/external_client/src/paragraph_system_fonts.cpp).
## Building

### Bazel

Depend on the public aliases in Skia's root `BUILD.bazel`. The example above
uses:

```python
cc_binary(
    name = "paragraph_system_fonts",
    srcs = ["src/paragraph_system_fonts.cpp"],
    deps = [
        "@skia//:core",
        "@skia//:png_encode_codec",
        "@skia//:skparagraph_harfbuzz_skunicode",
    ] + select({
        "@platforms//os:linux": [
            "@skia//:fontmgr_fontconfig",
            "@skia//:freetype_support",
            "@skia//:skunicode_icu",
        ],
        "@platforms//os:macos": [
            "@skia//:fontmgr_coretext",
            "@skia//:skunicode_apple",
        ],
        "@platforms//os:windows": [
            "@skia//:fontmgr_win_dw",
            "@skia//:skunicode_icu",
        ],
    }),
)
```

Only `skunicode_icu` and `skunicode_apple` are available in Bazel. The other
backends are GN only.

### GN

SkParagraph is built when `skia_enable_skparagraph`, `skia_enable_skshaper`,
`skia_use_harfbuzz` and at least one SkUnicode backend are enabled. Depend on
`//modules/skparagraph`; it already pulls in `//modules/skunicode` (public) and
`//modules/skshaper`.

For example, on macOS or iOS without ICU:

```
skia_use_icu = false
skia_use_apple_unicode = true
```

On Android, Linux, or Windows with the ICU library that is already on the OS:

```
skia_use_icu = true
skia_use_runtime_icu = true
```

Note that `skia_use_system_icu` defaults to `is_official_build && !is_canvaskit`,
so official builds link against the system ICU by default. Set
`skia_use_system_icu = false` explicitly in official builds if you want either
the bundled ICU or `skia_use_runtime_icu = true` (which needs
`//third_party/icu:headers`).

## SkUnicode backends

Each backend has its own factory. A build can include more than one backend;
the client decides which factory to call.

| Backend | GN arg | Bazel target | Factory | Platforms | Data |
|---|---|---|---|---|---|
| ICU, bundled | `skia_use_icu` (default) | `skunicode_icu` | `SkUnicodes::ICU::Make()` | all | ICU data compiled into the binary; on Windows `icudtl.dat` is loaded at run time |
| ICU, system (link time) | `skia_use_icu` + `skia_use_system_icu` | none | `SkUnicodes::ICU::Make()` | where `libicuuc` (or `libicu` on Android API 31+) is available to the linker | system ICU |
| ICU, system (run time) | `skia_use_icu` + `skia_use_runtime_icu` | `skunicode_icu` on Android | `SkUnicodes::ICU::Make()` | Android, Linux, Windows | `libicu.so` (Android NDK API 31+) / `libicuuc.so` / `libicuuc.so.<ver>` (`dlopen`), or `icu.dll` / `icuuc.dll` from System32 (`LoadLibraryExW`) |
| Apple | `skia_use_apple_unicode` | `skunicode_apple` | `SkUnicodes::Apple::Make()` | macOS, iOS | CoreFoundation + compiled-in property tables; no ICU data |
| libgrapheme | `skia_use_libgrapheme` | none | `SkUnicodes::Libgrapheme::Make()` | all | small compiled-in tables |
| ICU4X | `skia_use_icu4x` | none | `SkUnicodes::ICU4X::Make()` | all | ICU4X; experimental, some queries are not implemented |
| Client | `skia_use_client_icu` | none | `SkUnicodes::Client::Make(text, words, graphemeBreaks, lineBreaks)` | all; a CanvasKit build option | break positions computed by the caller |

The Apple, libgrapheme and client backends get bidi support from a small ICU
bidi subset (`third_party/icu_bidi` in GN, `@icu//:icu_bidi` in Bazel) that
does not need ICU data. ICU4X uses its own bidi implementation. The headers are
in `modules/skunicode/include/`.

`skia_use_bidi` (the `skunicode_bidi` target) provides only bidi and is not
enough for SkParagraph, which also needs break iterators.

Notes:

  * **Bundled ICU.** GN picks the data file per target: `android`, `ios`,
    `flutter` (WebAssembly only) or `common`; Bazel selects `android`, `ios`,
    `flutter` (WebAssembly) or `common` (macOS and the default). The `common`
    file is about 10.9 MB. On Windows the data is not embedded:
    `SkUnicodes::ICU::Make()` looks for `icudtl.dat` in the directory of the
    executable, then in the directory of the module that contains Skia, and
    returns `nullptr` if it is not found. GN copies the `common` `icudtl.dat`
    into the output directory.
  * **System ICU at link time.** `skia_use_system_icu = true` links against
    `icuuc` (or `libicu` on Android, where NDK headers require `ndk_api >= 31`)
    instead of building ICU from source.
  * **System ICU at run time.** `skia_use_runtime_icu = true` takes effect in GN
    when `is_android || is_linux || is_win` (with `skia_use_system_icu = false`
    in official builds). On Android, Skia tries the public NDK `libicu.so`
    (API 31+, unsuffixed C API symbols) first, then falls back to the
    platform-private `libicuuc.so` for platform builds. On Linux, Skia opens
    `libicuuc.so` with `dlopen`, or probes versioned SONAMEs `libicuuc.so.100`
    down to `libicuuc.so.44` when the unversioned symlink from `libicu-dev` /
    `libicu-devel` is absent, then resolves the versioned symbols it needs. On
    Windows, Skia loads `icu.dll` (Windows 10 1903+) or falls back to
    `icuuc.dll` (Windows 10 1703+) from System32 using
    `LoadLibraryExW(LOAD_LIBRARY_SEARCH_SYSTEM32)` and resolves the unsuffixed
    C API symbols. No ICU code or `icudtl.dat` is bundled into the binary.
    Bazel enables this mode on Android only.
  * **Apple.** Uses `CFStringTokenizer` for line, word and sentence breaking,
    `CFStringGetRangeOfComposedCharactersAtIndex` for grapheme clusters, and
    `CFStringUppercase` for `toUpper()`. Character properties (whitespace,
    control, ideographic and similar) come from tables compiled into Skia. Both
    GN (`//third_party/icu_bidi`) and Bazel (`@icu//:icu_bidi`) link only the
    bidi subset, so no ICU data is bundled.
  * **libgrapheme.** Implements the default Unicode segmentation rules. It does
    not do dictionary-based breaking, so word and line breaks for scripts such
    as Thai, Lao, Khmer and Myanmar differ from ICU.
  * **Client.** The caller computes word, grapheme and line break positions
    and passes them in. CanvasKit has a build option that uses this backend
    instead of ICU.

## Reducing ICU data size

The bundled ICU data is the largest part of a typical SkParagraph binary.
Options, from smallest change to largest:

  1. **Use a platform backend.** On macOS and iOS use the Apple backend (GN and
     Bazel). On Android (GN and Bazel), Linux (GN), and Windows (GN) use
     run-time system ICU.
  2. **Filter the bundled ICU data.** SkUnicode only uses ICU properties, break
     iterators and bidi; it does not need collation, formatting, time zone or
     conversion data. Enable `skia_icu_filter_data = true` in GN (or
     `--@icu//:filter_data` in Bazel) to run `third_party/icu/filter_icu_data.py`
     and strip the unused items (about 10.9 MB down to 3.3 MB on desktop;
     ignored on WebAssembly, which uses the small `flutter` data set, and with
     system ICU). Also set `skia_icu_filter_keep_cjdict = false`
     (`--@icu//:filter_keep_cjdict=False` in Bazel) to drop the 2 MB
     Chinese/Japanese dictionary (down to about 1.3 MB); Han and Kana word and
     `-u-lw-phrase` boundaries then fall back to the default rules. Code in the
     same binary that calls other ICU APIs (collation, formatting, etc.) will
     lack their data.
  3. **Link against the system ICU** with `skia_use_system_icu = true` where a
     system ICU is available.
  4. **Use libgrapheme or the client backend** if you accept their limitations
     or already have break data from elsewhere.

## Common problems

**`SkUnicode` factory returned `nullptr`.** `ParagraphBuilder::Build()` aborts
if it has no `SkUnicode`. Always check the factory result. Typical causes are a
missing `icudtl.dat` next to the binary on Windows with bundled ICU, or a
system ICU library (`libicu.so` / `libicuuc.so` on Android, `libicuuc.so` /
`libicuuc.so.<ver>` on Linux, or `icu.dll` / `icuuc.dll` in System32 on Windows)
that cannot be loaded or lacks the expected symbols with run-time ICU.

**Characters render as empty boxes (tofu).** Font fallback is enabled by default
in `FontCollection` and asks each font manager in order through
`SkFontMgr::matchFamilyStyleCharacter()`. If the only font manager is an empty
one (for example `SkFontMgr::RefEmpty()` or `fontmgr_empty_freetype` with a
single font), there is nothing to fall back to. Use the platform font manager
(`fontmgr_coretext`, `fontmgr_win_dw`, `fontmgr_fontconfig`, the Android font
manager), or register your own fonts with `setAssetFontManager()` and keep a
system manager as the default. Also check that the system actually has fonts
for the script.

**Wrong CJK glyph variants.** The locale from `TextStyle::setLocale()` is passed
to font fallback. Without it, Han characters may resolve to a Chinese font in
Japanese text or the other way round.

**Right-to-left paragraphs align and order incorrectly.** The paragraph base
direction is `TextDirection::kLtr` unless you call
`ParagraphStyle::setTextDirection(TextDirection::kRtl)`. SkUnicode resolves
bidi runs inside the paragraph, but it does not pick the base direction for
you.

**Two copies of ICU in one process.** The bundled ICU is built with
unversioned symbol names (`U_DISABLE_RENAMING=1`). If the process also loads
another ICU with the same names, such as the Windows `icu.dll` or an ICU used by
another library, the symbols can conflict. Prefer a single ICU: link Skia
against that ICU with `skia_use_system_icu = true`, load the OS ICU at run
time with `skia_use_runtime_icu = true`, or use a backend that does not need
ICU.

**Calling SkParagraph from several threads.** A `Paragraph` object is not
thread-safe: `layout()` and `paint()` update internal caches. Use one
`Paragraph` per thread or guard it with a lock.

## Reporting problems

File SkParagraph and SkUnicode bugs in the
[Skia issue tracker](https://issues.skia.org) and include the SkUnicode
backend, the font manager and the platform you use.
