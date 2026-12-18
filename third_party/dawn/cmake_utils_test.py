#!/usr/bin/env python3
#
# Copyright 2026 Google LLC
#
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

import subprocess
import unittest
from unittest import mock

import cmake_utils


class CmakeUtilsTest(unittest.TestCase):

  def test_resolve_cc_wrapper_empty_and_whitespace(self):
    self.assertEqual(cmake_utils.resolve_cc_wrapper(""), "")
    self.assertEqual(cmake_utils.resolve_cc_wrapper("   \t  "), "")

  def test_resolve_cc_wrapper_bare_names(self):
    self.assertEqual(cmake_utils.resolve_cc_wrapper("ccache"), "ccache")
    self.assertEqual(cmake_utils.resolve_cc_wrapper("sccache"), "sccache")
    self.assertEqual(cmake_utils.resolve_cc_wrapper("sccache.exe"), "sccache.exe")

  def test_resolve_cc_wrapper_posix_paths(self):
    with mock.patch.object(cmake_utils.os, "name", "posix"):
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper("/b/s/w/ir/ccache_linux/bin/ccache"),
          "/b/s/w/ir/ccache_linux/bin/ccache",
      )
      with mock.patch.object(
          cmake_utils.posixpath, "abspath", return_value="/work/ccache/bin/ccache"
      ) as mock_abspath:
        self.assertEqual(
            cmake_utils.resolve_cc_wrapper("../ccache/bin/ccache"),
            "/work/ccache/bin/ccache",
        )
        mock_abspath.assert_called_once_with("../ccache/bin/ccache")
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper('"/opt/my tools/bin/ccache"'),
          "/opt/my tools/bin/ccache",
      )
      # Literal backslashes in POSIX paths must not be rewritten to '/'.
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r"'/opt/a\b/ccache'"),
          r"/opt/a\b/ccache",
      )

  def test_resolve_cc_wrapper_windows_paths(self):
    with mock.patch.object(cmake_utils.os, "name", "nt"):
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r"C:\tools\sccache.exe"),
          "C:/tools/sccache.exe",
      )
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r'"C:\Program Files\sccache\sccache.exe"'),
          "C:/Program Files/sccache/sccache.exe",
      )
      # Unquoted Windows paths containing apostrophes should work.
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r"C:\Users\O'Brien\sccache.exe"),
          "C:/Users/O'Brien/sccache.exe",
      )
      # Single quotes are not cmd.exe delimiters, so spaces split tokens.
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r"'C:\Program Files\ccache\ccache.exe'"),
          "",
      )
      # Drive-relative paths like C:sccache.exe must be resolved via abspath.
      with mock.patch.object(
          cmake_utils.ntpath, "abspath", return_value=r"C:\work\sccache.exe"
      ) as mock_abspath:
        self.assertEqual(
            cmake_utils.resolve_cc_wrapper("C:sccache.exe"),
            "C:/work/sccache.exe",
        )
        mock_abspath.assert_called_once_with("C:sccache.exe")
      # Root-relative paths without a drive letter must also resolve via abspath
      # consistently across Python <=3.12 and 3.13+.
      with mock.patch.object(
          cmake_utils.ntpath, "abspath", return_value=r"D:\tools\sccache.exe"
      ) as mock_abspath:
        self.assertEqual(
            cmake_utils.resolve_cc_wrapper(r"\tools\sccache.exe"),
            "D:/tools/sccache.exe",
        )
        mock_abspath.assert_called_once_with(r"\tools\sccache.exe")
      # UNC paths are absolute and keep their server/share prefix.
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r"\\server\share\sccache.exe"),
          "//server/share/sccache.exe",
      )

  def test_resolve_cc_wrapper_rejects_unsupported_wrappers(self):
    self.assertEqual(
        cmake_utils.resolve_cc_wrapper(
            "../reclient/rewrapper -exec_root ../../ -cfg ../reclient_cfgs/rewrapper_linux.cfg"
        ),
        "",
    )
    self.assertEqual(
        cmake_utils.resolve_cc_wrapper("../../tools/clang-tidy.sh"), ""
    )
    self.assertEqual(cmake_utils.resolve_cc_wrapper("ccache --extra"), "")
    self.assertEqual(cmake_utils.resolve_cc_wrapper('"unterminated'), "")
    # Paths containing ';' would split CMake's launcher list.
    with mock.patch.object(cmake_utils.os, "name", "posix"):
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper("'/opt/a;b/ccache'"), ""
      )
      # Unexpanded shell/env syntax must fall back rather than be mangled.
      self.assertEqual(cmake_utils.resolve_cc_wrapper("~/bin/ccache"), "")
      self.assertEqual(cmake_utils.resolve_cc_wrapper("$HOME/bin/ccache"), "")
      self.assertEqual(cmake_utils.resolve_cc_wrapper("`echo /bin`/ccache"), "")
    with mock.patch.object(cmake_utils.os, "name", "nt"):
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r'"C:\a;b\sccache.exe"'), ""
      )
      # Unexpanded Windows env vars and embedded quotes must be rejected.
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r"%LOCALAPPDATA%\ccache\ccache.exe"), ""
      )
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r'C:\"tools"\sccache.exe'), ""
      )
      self.assertEqual(
          cmake_utils.resolve_cc_wrapper(r'"C:\Program Files"\sccache.exe'), ""
      )

  def test_get_compiler_launcher_args(self):
    self.assertEqual(
        cmake_utils.get_compiler_launcher_args("/usr/bin/ccache"),
        [
            "-DCMAKE_C_COMPILER_LAUNCHER=/usr/bin/ccache",
            "-DCMAKE_CXX_COMPILER_LAUNCHER=/usr/bin/ccache",
            "-DCMAKE_OBJC_COMPILER_LAUNCHER=/usr/bin/ccache",
            "-DCMAKE_OBJCXX_COMPILER_LAUNCHER=/usr/bin/ccache",
        ],
    )
    self.assertEqual(
        cmake_utils.get_compiler_launcher_args(""),
        [
            "-DCMAKE_C_COMPILER_LAUNCHER=",
            "-DCMAKE_CXX_COMPILER_LAUNCHER=",
            "-DCMAKE_OBJC_COMPILER_LAUNCHER=",
            "-DCMAKE_OBJCXX_COMPILER_LAUNCHER=",
        ],
    )

  def test_is_clang_compiler_both_clang(self):
    with mock.patch.object(
        cmake_utils.subprocess,
        "check_output",
        return_value=b"Apple clang version 17.0.0\n",
    ):
      self.assertTrue(cmake_utils.is_clang_compiler("clang", "clang++"))

  def test_is_clang_compiler_mixed_or_gcc(self):
    with mock.patch.object(
        cmake_utils.subprocess,
        "check_output",
        side_effect=[b"clang version 22.1.0\n", b"g++ (Debian) 12.2.0\n"],
    ):
      self.assertFalse(cmake_utils.is_clang_compiler("clang", "g++"))

    with mock.patch.object(
        cmake_utils.subprocess,
        "check_output",
        return_value=b"gcc (Ubuntu) 13.2.0\n",
    ):
      self.assertFalse(cmake_utils.is_clang_compiler("cc", "c++"))

  def test_is_clang_compiler_errors(self):
    with mock.patch.object(
        cmake_utils.subprocess,
        "check_output",
        side_effect=OSError("not found"),
    ):
      self.assertFalse(cmake_utils.is_clang_compiler("missing", "missing++"))

    with mock.patch.object(
        cmake_utils.subprocess,
        "check_output",
        side_effect=subprocess.CalledProcessError(1, ["cc", "--version"]),
    ):
      self.assertFalse(cmake_utils.is_clang_compiler("cc", "c++"))

  def test_should_normalize_compilation_dir(self):
    self.assertFalse(
        cmake_utils.should_normalize_compilation_dir("", "Darwin", "clang", "clang++")
    )
    self.assertFalse(
        cmake_utils.should_normalize_compilation_dir(
            "sccache", "Windows", "clang-cl", "clang-cl"
        )
    )
    self.assertTrue(
        cmake_utils.should_normalize_compilation_dir(
            "ccache", "Android", "cc", "c++", use_android_ndk=True
        )
    )
    with mock.patch.object(
        cmake_utils, "is_clang_compiler", return_value=False
    ):
      self.assertFalse(
          cmake_utils.should_normalize_compilation_dir(
              "ccache", "Android", "cc", "c++", use_android_ndk=False
          )
      )
    with mock.patch.object(
        cmake_utils, "is_clang_compiler", return_value=True
    ):
      self.assertTrue(
          cmake_utils.should_normalize_compilation_dir(
              "ccache", "Darwin", "clang", "clang++"
          )
      )
    with mock.patch.object(
        cmake_utils, "is_clang_compiler", return_value=False
    ):
      self.assertFalse(
          cmake_utils.should_normalize_compilation_dir(
              "ccache", "Linux", "cc", "c++"
          )
      )


if __name__ == "__main__":
  unittest.main()
