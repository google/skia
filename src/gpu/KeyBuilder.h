/*
 * Copyright 2021 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef skgpu_KeyBuilder_DEFINED
#define skgpu_KeyBuilder_DEFINED

#include "include/core/SkString.h"
#include "include/private/SkAssert.h"
#include "include/private/SkAttributes.h"
#include "include/private/SkOnlyStackAllocatable.h"
#include "include/private/SkTArray.h"

#include <cstdint>
#include <string_view>

namespace skgpu {

class KeyBuilder {
public:
    SK_ONLY_STACK_ALLOCATABLE;

    KeyBuilder(skia_private::TArray<uint32_t, true>* data) : fData(data) {}
    KeyBuilder(const KeyBuilder&) = delete;
    KeyBuilder& operator=(const KeyBuilder&) = delete;

    ~KeyBuilder() {
        // Ensure that flush was called before we went out of scope
        SkASSERT(fBitsUsed == 0);
    }

    void addBits(uint32_t numBits, uint32_t val, std::string_view label) {
        SkASSERT(numBits > 0 && numBits <= 32);
        SkASSERT(numBits == 32 || (val < (1u << numBits)));

        fCurValue |= (val << fBitsUsed);
        fBitsUsed += numBits;

        if (fBitsUsed >= 32) {
            // Overflow, start a new working value
            fData->push_back(fCurValue);
            uint32_t excess = fBitsUsed - 32;
            fCurValue = excess ? (val >> (numBits - excess)) : 0;
            fBitsUsed = excess;
        }

        SkASSERT(fCurValue < (1u << fBitsUsed));

        if (fDescription) SK_UNLIKELY {
            this->appendBitsDescription(val, label);
        }
    }

    void addBytes(uint32_t numBytes, const void* data, std::string_view label) {
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
        for (; numBytes --> 0; bytes++) {
            this->addBits(8, *bytes, label);
        }
    }

    void addBool(bool b, std::string_view label) {
        this->addBits(1, b, label);
    }

    void add32(uint32_t v, std::string_view label = "unknown") {
        this->addBits(32, v, label);
    }

    void appendComment(const char* comment) {
        if (fDescription) SK_UNLIKELY {
            this->appendCommentSlow(comment);
        }
    }

    // Introduces a word-boundary in the key. Must be called before using the key with any cache,
    // but can also be called to create a break between generic data and backend-specific data.
    void flush() {
        if (fBitsUsed) {
            fData->push_back(fCurValue);
            fCurValue = 0;
            fBitsUsed = 0;
        }
    }

protected:
    KeyBuilder(skia_private::TArray<uint32_t, true>* data, SkString* description)
            : fData(data), fDescription(description) {}

private:
    SK_NEVER_INLINE void appendBitsDescription(uint32_t val, std::string_view label) {
        fDescription->appendf("%.*s: %u\n", (int)label.size(), label.data(), val);
    }

    SK_NEVER_INLINE void appendCommentSlow(const char* comment) {
        fDescription->appendf("%s\n", comment);
    }

    skia_private::TArray<uint32_t, true>* fData;
    SkString* fDescription = nullptr;
    uint32_t fCurValue = 0;
    uint32_t fBitsUsed = 0;  // ... in current value
};

class StringKeyBuilder : public KeyBuilder {
public:
    StringKeyBuilder(skia_private::TArray<uint32_t, true>* data)
            : KeyBuilder(data, &fDescription) {}

    SkString description() const { return fDescription; }

private:
    SkString fDescription;
};

} // namespace skgpu

#endif // skgpu_KeyBuilder_DEFINED
