#!/usr/bin/env python3
"""Unit tests for scripts/fetch_rootless_runtime.py."""

import unittest

import fetch_rootless_runtime as frr

SAMPLE_INDEX = """\
Package: proot
Version: 5.1.107.105
Filename: pool/main/p/proot/proot_5.1.107.105_aarch64.deb
Size: 116476
SHA256: 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
Description: Emulate chroot, bind mount and binfmt_misc
 continuation line

Package: qemu-system-i386-headless
Version: 1:11.1.4
Filename: pool/main/q/qemu-system-i386-headless/qemu-system-i386-headless_1:11.1.4_aarch64.deb
Size: 2701620
SHA256: fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210
"""


class FetchRootlessRuntimeTest(unittest.TestCase):
    def test_parse_packages_index_handles_continuations(self) -> None:
        idx = frr.parse_packages_index(SAMPLE_INDEX)
        self.assertIn("proot", idx)
        self.assertEqual(idx["proot"]["Version"], "5.1.107.105")
        self.assertEqual(idx["proot"]["Size"], "116476")
        self.assertIn("qemu-system-i386-headless", idx)
        self.assertTrue(idx["qemu-system-i386-headless"]["Filename"].endswith(".deb"))

    def test_bin_renames_include_android_so_names(self) -> None:
        self.assertEqual(frr.BIN_RENAMES["proot"], "libproot.so")
        self.assertEqual(frr.BIN_RENAMES["qemu-system-i386"], "libqemu_system_i386.so")
        self.assertEqual(frr.BIN_RENAMES["qemu-system-x86_64"], "libqemu_system_x86_64.so")

    def test_unversion_so_strips_soname_suffix(self) -> None:
        self.assertEqual(frr.unversion_so("libz.so.1"), "libz.so")
        self.assertEqual(frr.unversion_so("libglib-2.0.so.0.8200.0"), "libglib-2.0.so")
        self.assertEqual(frr.unversion_so("libc++_shared.so"), "libc++_shared.so")
        self.assertIn("libz.so", frr.SYSTEM_LIBS)


if __name__ == "__main__":
    unittest.main()
