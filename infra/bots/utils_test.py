#!/usr/bin/env python3
#
# Copyright 2026 Google LLC
#
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.


"""Tests for utils."""


import hashlib
import io
import os
import stat
import tarfile
import unittest
from unittest import mock
import utils


class UtilsTest(unittest.TestCase):

  def test_verify_sha256_matches(self):
    payload = b'ccache test archive contents'
    digest = hashlib.sha256(payload).hexdigest()
    with utils.tmp_dir():
      with open('archive.tar.gz', 'wb') as f:
        f.write(payload)
      utils.verify_sha256('archive.tar.gz', digest)
      utils.verify_sha256('archive.tar.gz', digest.upper())

  def test_verify_sha256_mismatch(self):
    with utils.tmp_dir():
      with open('archive.tar.gz', 'wb') as f:
        f.write(b'actual content')
      with self.assertRaises(ValueError):
        utils.verify_sha256('archive.tar.gz', '0' * 64)

  def test_download_and_verify_success(self):
    payload = b'downloaded bytes'
    digest = hashlib.sha256(payload).hexdigest()

    def write_dest(cmd):
      dest = cmd[cmd.index('-o') + 1]
      with open(dest, 'wb') as f:
        f.write(payload)

    with utils.tmp_dir():
      with mock.patch.object(utils.subprocess, 'check_call',
                             side_effect=write_dest) as check_call:
        utils.download_and_verify('https://example.com/a.tar.gz', 'a.tar.gz',
                                  digest)
      check_call.assert_called_once_with(
          ['curl', '-fsSL', '-o', 'a.tar.gz', '--',
           'https://example.com/a.tar.gz'])
      self.assertTrue(os.path.exists('a.tar.gz'))

  def test_download_and_verify_removes_bad_file(self):
    def write_dest(cmd):
      dest = cmd[cmd.index('-o') + 1]
      with open(dest, 'wb') as f:
        f.write(b'corrupt bytes')

    with utils.tmp_dir():
      with mock.patch.object(utils.subprocess, 'check_call',
                             side_effect=write_dest):
        with self.assertRaises(ValueError):
          utils.download_and_verify('https://example.com/a.tar.gz', 'a.tar.gz',
                                    '0' * 64)
      self.assertFalse(os.path.exists('a.tar.gz'))

  def test_download_and_verify_removes_partial_file_on_curl_error(self):
    def fail_mid_download(cmd):
      dest = cmd[cmd.index('-o') + 1]
      with open(dest, 'wb') as f:
        f.write(b'partial')
      raise utils.subprocess.CalledProcessError(18, cmd)

    with utils.tmp_dir():
      with mock.patch.object(utils.subprocess, 'check_call',
                             side_effect=fail_mid_download):
        with self.assertRaises(utils.subprocess.CalledProcessError):
          utils.download_and_verify('https://example.com/a.tar.gz', 'a.tar.gz',
                                    '0' * 64)
      self.assertFalse(os.path.exists('a.tar.gz'))

  def test_extract_tar_and_copy(self):
    payload = b'#!/bin/sh\necho ccache\n'
    with utils.tmp_dir():
      with tarfile.open('pkg.tar.gz', 'w:gz') as tf:
        info = tarfile.TarInfo(name='pkg-1.0/ccache')
        info.size = len(payload)
        info.mode = 0o644
        tf.addfile(info, io.BytesIO(payload))

      dst = os.path.join('out', 'bin', 'ccache')
      utils.extract_tar_and_copy('pkg.tar.gz', 'pkg-1.0/ccache', dst,
                                 mode=0o755)
      with open(dst, 'rb') as f:
        self.assertEqual(f.read(), payload)
      if os.name != 'nt':
        self.assertEqual(stat.S_IMODE(os.stat(dst).st_mode), 0o755)
      # Extraction happens in an isolated temp dir, not in cwd.
      self.assertFalse(os.path.exists('pkg-1.0'))


if __name__ == '__main__':
  unittest.main()
