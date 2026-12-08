#!/usr/bin/env python3
# Copyright 2026 Google LLC
#
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

'''
Writes a copy of an ICU common data package (icudtl.dat) that keeps only the items SkUnicode
loads, laid out the way `icupkg -r` writes it

Usage: filter_icu_data.py <input icudtl.dat> <output icudtl.dat> [--drop-cjdict]
'''

import argparse
import fnmatch
import struct
import sys

# Item names without the "icudt<version><endianness>/" prefix
KEEP = [
    'brkitr/*',           # break rules, dictionaries, and the locale bundles that select them
    'nfkc.nrm',           # the CJK dictionary engine normalizes with NFKC
    'uemoji.icu',         # UCHAR_EMOJI* properties
    'keyTypeData.res',    # converts BCP 47 `-u-` keywords in locale tags
    'timezoneTypes.res',  # referenced by keyTypeData's type map
]
DROP = [
    # Phrase breaking uses the ML model only with UCONFIG_USE_ML_PHRASE_BREAKING, which
    # third_party/icu does not set; otherwise it uses cjdict
    'brkitr/jaml.res',
]
CJDICT = 'brkitr/cjdict.dict'

# ICU aligns every item in a package to 16 bytes
ALIGNMENT = 16


def short_name(name):
    return name.decode('ascii').split('/', 1)[1]


def matches(name, patterns):
    return any(fnmatch.fnmatchcase(name, p) for p in patterns)


def read_items(data, path):
    if data[2:4] != b'\xda\x27' or data[12:16] != b'CmnD' or data[8] != 0 or data[9] != 0:
        sys.exit('%s is not a little-endian ICU common data package' % path)
    toc = struct.unpack_from('<H', data, 0)[0]
    if toc % ALIGNMENT:
        sys.exit('%s has an unaligned table of contents' % path)
    count = struct.unpack_from('<I', data, toc)[0]
    entries = [struct.unpack_from('<II', data, toc + 4 + 8 * i) for i in range(count)]
    if any(a[1] > b[1] for a, b in zip(entries, entries[1:])):
        sys.exit('%s has items out of order' % path)
    items = []
    for i, (name_offset, data_offset) in enumerate(entries):
        name_start = toc + name_offset
        name = data[name_start:data.index(b'\0', name_start)]
        end = toc + entries[i + 1][1] if i + 1 < count else len(data)
        items.append((name, data[toc + data_offset:end]))
    return data[:toc], items


def write_package(header, items):
    names = b''.join(name + b'\0' for name, _ in items)
    name_offset = 4 + 8 * len(items)
    padding = -(name_offset + len(names)) % ALIGNMENT
    data_offset = name_offset + len(names) + padding

    out = [header, struct.pack('<I', len(items))]
    for name, item in items:
        out.append(struct.pack('<II', name_offset, data_offset))
        name_offset += len(name) + 1
        data_offset += len(item)
    out += [names, b'\xaa' * padding] + [item for _, item in items]
    return b''.join(out)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('input')
    parser.add_argument('output')
    parser.add_argument('--drop-cjdict', action='store_true',
                        help='drop the 2 MB Chinese/Japanese dictionary; word and phrase '
                             'boundaries in Han and Kana then fall back to the rules')
    args = parser.parse_args()

    drop = DROP + ([CJDICT] if args.drop_cjdict else [])
    with open(args.input, 'rb') as f:
        header, items = read_items(f.read(), args.input)
    kept = [(name, item) for name, item in items
            if matches(short_name(name), KEEP) and not matches(short_name(name), drop)]
    kept_names = [short_name(name) for name, _ in kept]
    missing = [p for p in KEEP if not any(fnmatch.fnmatchcase(n, p) for n in kept_names)]
    if missing:
        # An ICU roll renamed or moved data SkUnicode needs
        sys.exit('%s has no items matching %s' % (args.input, ', '.join(missing)))
    with open(args.output, 'wb') as f:
        f.write(write_package(header, kept))


if __name__ == '__main__':
    main()
