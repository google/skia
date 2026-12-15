#!/usr/bin/env python3
# Copyright 2026 Google LLC
#
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.
"""Generates modules/skunicode/src/SkUnicode_apple_tables.h from the Unicode Character
Database, so SkUnicode_apple answers getScript and isNonSpacingMark and classifies words the
way ICU does. Use the UCD version of third_party/externals/icu (U_UNICODE_VERSION in uchar.h):

  curl -O https://www.unicode.org/Public/17.0.0/ucd/Scripts.txt
  curl -O https://www.unicode.org/Public/17.0.0/ucd/PropertyValueAliases.txt
  curl -O https://www.unicode.org/Public/17.0.0/ucd/extracted/DerivedGeneralCategory.txt
  curl -O https://www.unicode.org/Public/17.0.0/ucd/PropList.txt
  curl -O https://www.unicode.org/Public/17.0.0/ucd/auxiliary/WordBreakProperty.txt
  python3 tools/unicode/generate_skunicode_tables.py 17.0.0 <dir with the five files> \
      > modules/skunicode/src/SkUnicode_apple_tables.h
"""

import os
import sys

MAX_CODE_POINT = 0x10FFFF


def parse_ucd(path):
    """Yields (first, last, value) for every data line of a UCD range file"""
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.split('#')[0].strip()
            if not line:
                continue
            fields = [field.strip() for field in line.split(';')]
            first, _, last = fields[0].partition('..')
            yield int(first, 16), int(last or first, 16), fields[1]


def script_short_names(path):
    """Maps each long Script value name (Latin) to its ISO 15924 code (Latn)"""
    names = {}
    with open(path, encoding='utf-8') as f:
        for line in f:
            fields = [field.strip() for field in line.split('#')[0].split(';')]
            # PropertyValueAliases.txt rows for Script are: sc ; <ISO 15924 tag> ; <long name>
            if len(fields) >= 3 and fields[0] == 'sc':
                names[fields[2]] = fields[1]
    return names


def script_ranges(ucd_dir):
    """Returns the ISO 15924 tags and the (first, tag index) start of every run of code points
    that share a script, covering 0..MAX_CODE_POINT; unlisted code points are Zzzz"""
    short = script_short_names(os.path.join(ucd_dir, 'PropertyValueAliases.txt'))
    scripts = ['Zzzz'] * (MAX_CODE_POINT + 1)
    for first, last, name in parse_ucd(os.path.join(ucd_dir, 'Scripts.txt')):
        scripts[first:last + 1] = [short[name]] * (last - first + 1)
    tags = sorted(set(scripts))
    # Each range keeps its tag index in 8 bits next to a 24-bit first code point
    assert len(tags) <= 256
    index = {tag: i for i, tag in enumerate(tags)}
    starts = [(c, index[scripts[c]]) for c in range(MAX_CODE_POINT + 1)
              if c == 0 or scripts[c] != scripts[c - 1]]
    return tags, starts


def ucd_path(ucd_dir, subdir, name):
    """Accepts either an unpacked UCD tree (extracted/, auxiliary/) or a flat directory of curl
    downloads"""
    path = os.path.join(ucd_dir, subdir, name)
    return path if os.path.exists(path) else os.path.join(ucd_dir, name)


def merged_ranges(rows):
    """Returns the sorted, merged inclusive ranges of (first, last) rows"""
    ranges = []
    # UCD files group rows by value, so sort by code point for binary search
    for first, last in sorted(rows):
        if ranges and ranges[-1][1] + 1 >= first:
            ranges[-1] = (ranges[-1][0], max(ranges[-1][1], last))
        else:
            ranges.append((first, last))
    return ranges


def mark_ranges(ucd_dir):
    """Returns the merged inclusive ranges of General_Category Mn and Me"""
    path = ucd_path(ucd_dir, 'extracted', 'DerivedGeneralCategory.txt')
    return merged_ranges((first, last) for first, last, category in parse_ucd(path)
                         if category in ('Mn', 'Me'))


def word_ideographic_ranges(ucd_dir):
    """Returns the merged inclusive ranges of the code points ICU word rules give status 400
    (UBRK_WORD_IDEO): Ideographic, Script Hiragana and Word_Break Katakana"""
    sources = [(os.path.join(ucd_dir, 'PropList.txt'), 'Ideographic'),
               (os.path.join(ucd_dir, 'Scripts.txt'), 'Hiragana'),
               (ucd_path(ucd_dir, 'auxiliary', 'WordBreakProperty.txt'), 'Katakana')]
    return merged_ranges((first, last) for path, wanted in sources
                         for first, last, value in parse_ucd(path) if value == wanted)


def emit(items, per_line):
    """Prints items as comma-separated rows of per_line entries, indented by 8 spaces"""
    for i in range(0, len(items), per_line):
        print('        ' + ' '.join(item + ',' for item in items[i:i + per_line]))


def main():
    """Reads the UCD version and directory from argv and prints SkUnicode_apple_tables.h"""
    version, ucd_dir = sys.argv[1], sys.argv[2]
    tags, starts = script_ranges(ucd_dir)
    marks = mark_ranges(ucd_dir)
    ideographs = word_ideographic_ranges(ucd_dir)
    print(f'''/*
 * Copyright 2026 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
// Generated by tools/unicode/generate_skunicode_tables.py from Unicode {version}; do not edit
#ifndef SkUnicode_apple_tables_DEFINED
#define SkUnicode_apple_tables_DEFINED

#include "include/core/SkFourByteTag.h"
#include "include/core/SkTypes.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace SkUnicodeTables {{

// ISO 15924 tags of the Script property values, indexed by ScriptRange::script
inline constexpr std::array<SkFourByteTag, {len(tags)}> kScriptTags{{{{''')
    emit([f"SkSetFourByteTag('{t[0]}', '{t[1]}', '{t[2]}', '{t[3]}')" for t in tags], 2)
    print(f'''}}}};

// A run of code points with one script; it ends where the next range starts
struct ScriptRange {{
    uint32_t first : 24;
    uint32_t script : 8;
}};

// Sorted runs that cover U+0000..U+10FFFF, unassigned code points included (Zzzz)
inline constexpr std::array<ScriptRange, {len(starts)}> kScriptRanges{{{{''')
    emit([f'{{0x{c:04X}, {i}}}' for c, i in starts], 5)
    print(f'''}}}};
static_assert(std::is_sorted(kScriptRanges.begin(),
                             kScriptRanges.end(),
                             [](ScriptRange a, ScriptRange b) {{ return a.first < b.first; }}));

// Sorted, disjoint inclusive ranges of General_Category Mn (Nonspacing_Mark) and Me
// (Enclosing_Mark)
inline constexpr std::array<std::pair<SkUnichar, SkUnichar>, {len(marks)}>
        kNonSpacingMarkRanges{{{{''')
    emit([f'{{0x{a:04X}, 0x{b:04X}}}' for a, b in marks], 4)
    print(f'''}}}};
static_assert(std::is_sorted(kNonSpacingMarkRanges.begin(), kNonSpacingMarkRanges.end()));

// Sorted, disjoint inclusive ranges whose words ICU numbers UBRK_WORD_IDEO: Ideographic, Script
// Hiragana and Word_Break Katakana
inline constexpr std::array<std::pair<SkUnichar, SkUnichar>, {len(ideographs)}>
        kWordIdeographicRanges{{{{''')
    emit([f'{{0x{a:04X}, 0x{b:04X}}}' for a, b in ideographs], 4)
    print('''}};
static_assert(std::is_sorted(kWordIdeographicRanges.begin(), kWordIdeographicRanges.end()));

}  // namespace SkUnicodeTables

#endif  // SkUnicode_apple_tables_DEFINED''')


if __name__ == '__main__':
    main()
