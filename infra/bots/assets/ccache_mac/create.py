#!/usr/bin/env python3
#
# Copyright 2016 Google Inc.
#
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.


"""Create a ccache binary for mac hosts."""


import argparse
import os
import sys

FILE_DIR = os.path.dirname(os.path.abspath(__file__))
INFRA_BOTS_DIR = os.path.realpath(os.path.join(FILE_DIR, os.pardir, os.pardir))
sys.path.insert(0, INFRA_BOTS_DIR)
import utils


VERSION = '4.14.4'
ARCHIVE = 'ccache-%s-darwin.tar.gz' % VERSION
URL = 'https://github.com/ccache/ccache/releases/download/v%s/%s' % (
    VERSION, ARCHIVE)
SHA256 = 'de1429cbcd37d761c5b01153aa99f6f7df7b9a6796d0bd6661bea72782954c72'


def create_asset(target_dir):
  dst_bin = os.path.abspath(os.path.join(target_dir, 'bin', 'ccache'))
  with utils.tmp_dir():
    utils.download_and_verify(URL, ARCHIVE, SHA256)
    # Copy the universal binary unmodified rather than running install.sh,
    # whose patch-binary.py invalidates the arm64 Mach-O code signature.
    utils.extract_tar_and_copy(
        ARCHIVE,
        os.path.join('ccache-%s-darwin' % VERSION, 'ccache'),
        dst_bin,
        mode=0o755)


def main():
  parser = argparse.ArgumentParser()
  parser.add_argument('--target_dir', '-t', required=True)
  args = parser.parse_args()
  create_asset(args.target_dir)


if __name__ == '__main__':
  main()
