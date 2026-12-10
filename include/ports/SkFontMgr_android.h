/*
 * Copyright 2015 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef SkFontMgr_android_DEFINED
#define SkFontMgr_android_DEFINED

#include "include/core/SkRefCnt.h"

#include <memory>
#include <string_view>

class SkFontMgr;
class SkFontScanner;
class SkTypeface;

struct SkFontMgr_Android_CustomFonts {
    /** When specifying custom fonts, indicates how to use system fonts. */
    enum SystemFontUse {
        kOnlyCustom, /** Use only custom fonts. NDK compliant. */
        kPreferCustom, /** Use custom fonts before system fonts. */
        kPreferSystem /** Use system fonts before custom fonts. */
    };
    /** Whether or not to use system fonts. */
    SystemFontUse fSystemFontUse;

    /** Base path to resolve relative font file names. If a directory, should end with '/'. */
    const char* fBasePath;

    /** Optional custom configuration file to use. */
    const char* fFontsXml;

    /** Optional custom configuration file for fonts which provide fallback.
     *  In the new style (version > 21) fontsXml format is used, this should be NULL.
     */
    const char* fFallbackFontsXml;

    /** Optional custom flag. If set to true the SkFontMgr will acquire all requisite
     *  system IO resources on initialization.
     */
    bool fIsolated;
};

/** Create a font manager for Android. If 'custom' is NULL, use only system fonts.
 *  When custom == nullptr or !custom->fIsolated, typefaces realize lazily and
 *  scanner must be thread-safe.
 */
SK_API sk_sp<SkFontMgr> SkFontMgr_New_Android(const SkFontMgr_Android_CustomFonts* custom,
                                              std::unique_ptr<SkFontScanner> scanner);

/** Wrap an existing typeface as an Android system typeface reporting `familyName`.
 *
 *  @param realTypeface The backing typeface to wrap.
 *  @param familyName   The Android family name to report from `getFamilyName()` and
 *                      `getFontDescriptor()`.
 *  @pre If non-null and `familyName` is non-empty, `realTypeface` must be a direct Fontations or
 *       FreeType typeface (not an already-wrapped system typeface or another backend). Passing an
 *       unsupported typeface will abort when creating a scaler context.
 *  @return A wrapped Android system typeface, or `realTypeface` unchanged if it is nullptr or
 *          `familyName` is empty.
 */
SK_API sk_sp<SkTypeface> SkTypeface_Make_AndroidSystem(sk_sp<SkTypeface> realTypeface,
                                                       std::string_view familyName);
#endif // SkFontMgr_android_DEFINED
