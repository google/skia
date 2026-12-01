/*
 * Copyright 2021 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "include/core/SkString.h"
#include "include/core/SkTypes.h"
#include "include/private/SkTo.h"
#include "modules/skunicode/src/SkUnicode_icupriv.h"

#include <array>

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
    ~SkICUDynamicLib() { this->close(); }

    // Closes the current library and opens the next platform candidate; false when none is left
    bool openNext();
    void* resolve(const char name[]);
    std::unique_ptr<SkICULib> makeLib();

    // Resolved function pointers live for the whole process, so the library must stay loaded
    void keepLoaded() { fHandle = nullptr; }

private:
#if !defined(SK_BUILD_FOR_WIN)
    bool open(const char name[], bool versionedSymbols);
#endif
    void close();

    size_t fNext = 0;
#if defined(SK_BUILD_FOR_WIN)
    HMODULE fHandle = nullptr;
#else
    void* fHandle = nullptr;
    bool fVersionedSymbols = false;
    int fVersion = -1;
#endif
};

#if defined(SK_BUILD_FOR_WIN)

// Windows 10 1703 added ICU as icuuc.dll (common) + icuin.dll (i18n); 1903 merged both into
// icu.dll. We need only common, so icuuc.dll covers pre-1903 systems. Source:
// https://learn.microsoft.com/windows/win32/intl/international-components-for-unicode--icu-
constexpr std::array kLibNames = {L"icu.dll", L"icuuc.dll"};

// LOAD_LIBRARY_SEARCH_SYSTEM32 skips the app dir and PATH, so a same-named DLL cannot replace it
bool SkICUDynamicLib::openNext() {
    this->close();
    while (fNext < kLibNames.size()) {
        fHandle = LoadLibraryExW(kLibNames[fNext++], nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (fHandle) {
            return true;
        }
    }
    return false;
}

void SkICUDynamicLib::close() {
    if (fHandle) {
        FreeLibrary(fHandle);
        fHandle = nullptr;
    }
}

// Windows ICU, like the NDK libicu.so, exports plain names (u_isspace), unlike upstream builds
// (u_isspace_74)
void* SkICUDynamicLib::resolve(const char name[]) {
    return reinterpret_cast<void*>(GetProcAddress(fHandle, name));
}

#else

// ICU major version range for both the libicuuc.so.<ver> SONAME and the <symbol>_<ver> suffix
constexpr int kMinVer = 44;
constexpr int kMaxVer = 100;

struct SkICULibName {
    const char* name;
    bool versionedSymbols;  // exports carry the ICU major version suffix, e.g. ubrk_open_74
};

#if defined(SK_BUILD_FOR_ANDROID)
// libicu.so is the public NDK ICU (API 31+) with unsuffixed exports. libicuuc.so is private to
// the platform: linker namespaces hide it from apps, but platform builds can still load it
constexpr std::array kLibNames = {SkICULibName{"libicu.so", false},
                                  SkICULibName{"libicuuc.so", true}};
#else
// On Linux the unversioned name exists only with the ICU dev package
constexpr std::array kLibNames = {SkICULibName{"libicuuc.so", true}};
#endif

bool SkICUDynamicLib::openNext() {
    this->close();
    while (fNext < kLibNames.size()) {
        const SkICULibName& lib = kLibNames[fNext++];
        if (this->open(lib.name, lib.versionedSymbols)) {
            return true;
        }
    }
#if !defined(SK_BUILD_FOR_ANDROID)
    // Without the ICU dev package Linux ships only libicuuc.so.<ver>; newest first when several
    // coexist. Android has no versioned ICU SONAMEs, so probing them there only wastes dlopen calls
    while (fNext < kLibNames.size() + (kMaxVer - kMinVer + 1)) {
        const int ver = kMaxVer - SkToInt(fNext++ - kLibNames.size());
        if (this->open(SkStringPrintf("libicuuc.so.%d", ver).c_str(), true)) {
            return true;
        }
    }
#endif
    return false;
}

bool SkICUDynamicLib::open(const char name[], bool versionedSymbols) {
    fHandle = dlopen(name, RTLD_LAZY);
    fVersionedSymbols = versionedSymbols;
    fVersion = -1;
    return fHandle != nullptr;
}

void SkICUDynamicLib::close() {
    if (fHandle) {
        dlclose(fHandle);
        fHandle = nullptr;
    }
}

void* SkICUDynamicLib::resolve(const char name[]) {
    if (!fVersionedSymbols) {
        return dlsym(fHandle, name);
    }

    // Upstream ICU appends its major version to every C symbol (unicode/urename.h), and the OS
    // version is unknown at build time, so probe name_44 .. name_100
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

std::unique_ptr<SkICULib> SkICUDynamicLib::makeLib() {
    bool resolved_required_syms = true;

    auto resolve_sym = [&](const char name[], bool required = false) -> void* {
        void* addr = this->resolve(name);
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
        SkDEBUGF("ICU loader: failed to resolve required symbols.\n");
        return nullptr;
    }
    return std::make_unique<SkICULib>(lib);
}

}  // namespace

// A library missing required symbols does not end the search: the next candidate may be complete
std::unique_ptr<SkICULib> SkLoadICULib() {
    SkICUDynamicLib icu;
    while (icu.openNext()) {
        if (auto lib = icu.makeLib()) {
            icu.keepLoaded();
            return lib;
        }
    }
    SkDEBUGF("ICU loader: failed to load the system ICU library.\n");
    return nullptr;
}
