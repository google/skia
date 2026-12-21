Added optional ICU data filtering for bundled builds that only use `SkUnicode` (`SkParagraph` /
`SkShaper`). In GN, `skia_icu_filter_data = true` (off by default) strips `icudtl.dat` down to the
break-iterator, normalization, emoji, and locale-keyword data `SkUnicode` loads (10.9 MB to 3.3 MB
on desktop common data). When `skia_icu_filter_data = true`, setting
`skia_icu_filter_keep_cjdict = false` (true by default) also drops the Chinese/Japanese word-break
dictionary (3.3 MB to 1.3 MB); word and `-u-lw-phrase` boundaries in Han and Kana text then fall
back to break rules. Bazel exposes the same flags as `--@icu//:filter_data` and
`--@icu//:filter_keep_cjdict=False` for targets that embed generated ICU data. Code calling other
ICU APIs such as collation or formatting should keep filtering off; WebAssembly, system ICU, and
Windows Bazel builds ignore these flags, and runtime ICU builds do not bundle `icudtl.dat`.
