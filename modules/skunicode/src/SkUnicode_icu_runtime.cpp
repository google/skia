/*
 * Copyright 2021 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkString.h"
#include "include/core/SkTypes.h"
#include "modules/skunicode/src/SkUnicode_icupriv.h"

#if defined(SK_BUILD_FOR_WIN)
#include "src/core/SkLeanWindows.h"
#else
#include <dlfcn.h>
#endif

// Uses the ICU that ships with the OS instead of a bundled copy (skia_use_runtime_icu in
// modules/skunicode/BUILD.gn). SkGetICULib() in SkUnicode_icu.cpp calls SkLoadICULib() once per
// process; if it returns nullptr, SkUnicodes::ICU::Make() returns nullptr. Only ICU's C API is
// called: it is stable across ICU versions, so //third_party/icu:headers provides declarations
// while the code runs against whatever ICU version the OS has. Every function in
// SKICU_EMIT_FUNCS (break iterators, BiDi, character properties, locales, UText) lives in ICU's
// "common" library

namespace {

// Owns the system ICU library handle and resolves its C API exports by name
class SkICUDynamicLib {
public:
    SkICUDynamicLib() = default;
    SkICUDynamicLib(const SkICUDynamicLib&) = delete;
    SkICUDynamicLib& operator=(const SkICUDynamicLib&) = delete;
    ~SkICUDynamicLib();

    bool open();
    void* resolve(const char name[]);

    // Resolved function pointers live for the whole process, so the library must stay loaded
    void keepLoaded() { fHandle = nullptr; }

private:
#if defined(SK_BUILD_FOR_WIN)
    HMODULE fHandle = nullptr;
#else
    void* fHandle = nullptr;
    int fVersion = -1;
#endif
};

#if defined(SK_BUILD_FOR_WIN)

SkICUDynamicLib::~SkICUDynamicLib() {
    if (fHandle) {
        FreeLibrary(fHandle);
    }
}

// Windows 10 1703 added ICU as icuuc.dll (common) + icuin.dll (i18n); 1903 merged both into
// icu.dll. We need only common, so icuuc.dll covers pre-1903 systems. Source:
// https://learn.microsoft.com/windows/win32/intl/international-components-for-unicode--icu-
// LOAD_LIBRARY_SEARCH_SYSTEM32 skips the app dir and PATH, so a same-named DLL cannot replace it
bool SkICUDynamicLib::open() {
    for (const wchar_t* name : {L"icu.dll", L"icuuc.dll"}) {
        fHandle = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (fHandle) {
            return true;
        }
    }
    return false;
}

// Windows ICU exports plain names (u_isspace), unlike upstream builds on POSIX (u_isspace_74)
void* SkICUDynamicLib::resolve(const char name[]) {
    return reinterpret_cast<void*>(GetProcAddress(fHandle, name));
}

#else

// ICU major version range for both the libicuuc.so.<ver> SONAME and the <symbol>_<ver> suffix
constexpr int kMinVer = 44;
constexpr int kMaxVer = 100;

SkICUDynamicLib::~SkICUDynamicLib() {
    if (fHandle) {
        dlclose(fHandle);
    }
}

bool SkICUDynamicLib::open() {
    // The unversioned name exists on Android and on Linux only with the ICU dev package
    fHandle = dlopen("libicuuc.so", RTLD_LAZY);
    // Linux runtime packages ship only libicuuc.so.<ver>; newest first when several coexist
    for (int ver = kMaxVer; !fHandle && ver >= kMinVer; --ver) {
        fHandle = dlopen(SkStringPrintf("libicuuc.so.%d", ver).c_str(), RTLD_LAZY);
    }
    return fHandle != nullptr;
}

// Upstream ICU appends its major version to every C symbol (unicode/urename.h), and the OS
// version is unknown at build time, so probe name_44 .. name_100
void* SkICUDynamicLib::resolve(const char name[]) {
    // First call performs a search to determine the actual lib version
    // Subsequent calls are pinned to the version found
    const auto search_to = fVersion > 0 ? fVersion : kMaxVer;
    fVersion             = fVersion > 0 ? fVersion : kMinVer;

    // Exits at search_to: at most kMaxVer - kMinVer + 1 probes
    for (;;) {
        const auto sym = SkStringPrintf("%s_%d", name, fVersion);
        if (auto* addr = dlsym(fHandle, sym.c_str())) {
            return addr;
        }

        if (fVersion == search_to) {
            break;
        }

        fVersion++;
    }
    return nullptr;
}

#endif

}  // namespace

std::unique_ptr<SkICULib> SkLoadICULib() {
    SkICUDynamicLib icu;
    if (!icu.open()) {
        SkDEBUGF("ICU loader: failed to open the system ICU library.\n");
        return nullptr;
    }

    bool resolved_required_syms = true;

    auto resolve_sym = [&](const char name[], bool required = false) -> void* {
        void* addr = icu.resolve(name);
        if (!addr && required) {
            resolved_required_syms = false;
        }
        return addr;
    };

    SkICULib lib {};

    // When using dlsym
    // *(void**)(&procPtr) = dlsym(self, "proc");
    // is non-standard, but safe for POSIX. Cannot write
    // *reinterpret_cast<void**>(&procPtr) = dlsym(self, "proc");
    // because clang has not implemented DR573. See http://clang.llvm.org/cxx_dr_status.html .
    #define SKICU_FUNC(fname) *(void**)(&lib.f_##fname) = resolve_sym(#fname, true);
    SKICU_EMIT_FUNCS

    // Optional: ubrk_clone exists only in ICU 69+ (2021), so an older system ICU such as the one
    // in Windows 10 version 1903 has only ubrk_safeClone; at least one of the two is required below
    *(void**)(&lib.f_ubrk_clone_)     = resolve_sym("ubrk_clone");
    *(void**)(&lib.f_ubrk_safeClone_) = resolve_sym("ubrk_safeClone");
    *(void**)(&lib.f_ubrk_getLocaleByType) = resolve_sym("ubrk_getLocaleByType");

    if (!resolved_required_syms || (!lib.f_ubrk_clone_ && !lib.f_ubrk_safeClone_)) {
        SkDEBUGF("ICU loader: failed to resolve required symbols.");
        return nullptr;
    }

    icu.keepLoaded();
    return std::make_unique<SkICULib>(lib);
}
