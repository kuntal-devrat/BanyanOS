import gzip
import hashlib
import json
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import import_cuttlefish as ic  # noqa: E402
import package_vrom  # noqa: E402

PAGE = 4096


def pad(blob, unit=PAGE):
    return blob + bytes(-len(blob) % unit)


def arm64_kernel(size=256):
    image = bytearray(size)
    image[56:60] = b"ARM\x64"
    return bytes(image)


def boot_image(version, kernel, ramdisk=b"", cmdline="", signature=b""):
    header = ic.BOOT_MAGIC + struct.pack("<4I", len(kernel), len(ramdisk), 0, ic.BOOT_HEADER_SIZE[version]) + bytes(16)
    header += struct.pack("<I", version) + cmdline.encode().ljust(1536, b"\0")
    if version == 4:
        header += struct.pack("<I", len(signature))
    return pad(header) + pad(kernel) + pad(ramdisk) + (pad(signature) if version == 4 else b"")


def vendor_boot_image(version, ramdisk=b"", cmdline="", fragments=(), bootconfig=b"", dtb=b"", page=PAGE):
    """fragments is a list of (type, name, data) and is only used by version 4."""
    blob = b"".join(data for _, _, data in fragments) if fragments else ramdisk
    table = b""
    offset = 0
    for kind, name, data in fragments:
        table += struct.pack("<3I", len(data), offset, kind) + name.encode().ljust(32, b"\0") + bytes(64)
        offset += len(data)
    header = ic.VENDOR_MAGIC + struct.pack("<5I", version, page, 0, 0, len(blob))
    header += cmdline.encode().ljust(2048, b"\0") + struct.pack("<I", 0) + bytes(16)
    header += struct.pack("<2IQ", ic.VENDOR_HEADER_SIZE[version], len(dtb), 0)
    if version == 4:
        header += struct.pack("<4I", len(table), len(fragments), 108, len(bootconfig))
    return pad(header, page) + pad(blob, page) + pad(dtb, page) + pad(table, page) + bootconfig


def lz4_literals(data):
    assert len(data) < 15
    return bytes([len(data) << 4]) + data


class BootImageTest(unittest.TestCase):
    def test_boot_v3_and_v4(self):
        for version in (3, 4):
            sig = b"SIG" if version == 4 else b""
            parsed = ic.parse_boot(boot_image(version, b"K" * 5000, b"R" * 10, "a=b c", sig))
            self.assertEqual(parsed["version"], version)
            self.assertEqual(parsed["kernel"], b"K" * 5000)
            self.assertEqual(parsed["ramdisk"], b"R" * 10)
            self.assertEqual(parsed["cmdline"], "a=b c")
            self.assertEqual(parsed["signature"], sig)

    def test_boot_without_ramdisk_or_trailing_padding(self):
        data = boot_image(4, b"K" * 100)
        self.assertEqual(ic.parse_boot(data[:2 * PAGE])["kernel"], b"K" * 100)

    def test_boot_errors(self):
        good = boot_image(4, b"K" * 100, b"R" * 100)
        for bad in (b"X" + good[1:], good[:100], good[:2 * PAGE + 10], boot_image(3, b"K")[:PAGE]):
            with self.assertRaises(ic.ImageError):
                ic.parse_boot(bad)
        old = bytearray(good)
        struct.pack_into("<I", old, 40, 2)
        with self.assertRaises(ic.ImageError):
            ic.parse_boot(bytes(old))

    def test_vendor_boot_v3(self):
        parsed = ic.parse_vendor_boot(vendor_boot_image(3, b"V" * 5000, "x=y", dtb=b"D" * 10))
        self.assertEqual(parsed["version"], 3)
        self.assertEqual(parsed["ramdisk"], b"V" * 5000)
        self.assertEqual(parsed["cmdline"], "x=y")
        self.assertEqual(parsed["fragments"], [])
        self.assertEqual(ic.vendor_ramdisk(parsed), b"V" * 5000)

    def test_vendor_boot_v4_table_and_bootconfig(self):
        fragments = [(1, "platform", b"P" * 6), (2, "recovery", b"Q" * 6), (3, "dlkm", b"D" * 5)]
        config = b'androidboot.a = "1"\n'
        parsed = ic.parse_vendor_boot(vendor_boot_image(4, cmdline="k=v", fragments=fragments, bootconfig=config, dtb=b"T" * 20))
        self.assertEqual([f["name"] for f in parsed["fragments"]], ["platform", "recovery", "dlkm"])
        self.assertEqual(parsed["bootconfig"], config)
        self.assertEqual(ic.vendor_ramdisk(parsed), b"P" * 6 + b"\0\0" + b"D" * 5 + b"\0\0\0")

    def test_vendor_boot_v4_other_page_size(self):
        parsed = ic.parse_vendor_boot(vendor_boot_image(4, b"V" * 100, fragments=[(1, "p", b"V" * 100)], bootconfig=b"a = 1\n", page=2048))
        self.assertEqual(parsed["fragments"][0]["data"], b"V" * 100)
        self.assertEqual(parsed["bootconfig"], b"a = 1\n")

    def test_vendor_boot_errors(self):
        good = vendor_boot_image(4, fragments=[(1, "p", b"V" * 100)])
        for bad in (b"X" + good[1:], good[:500], good[:PAGE + 10]):
            with self.assertRaises(ic.ImageError):
                ic.parse_vendor_boot(bad)
        damaged = bytearray(good)
        struct.pack_into("<I", damaged, 2120, 8)
        with self.assertRaises(ic.ImageError):
            ic.parse_vendor_boot(bytes(damaged))


class BootconfigTest(unittest.TestCase):
    def test_known_trailer(self):
        trailer = ic.build_trailer("a=1\n")
        self.assertEqual(trailer, b"a=1\n\0\0\0\0" + struct.pack("<II", 8, 217) + b"#BOOTCONFIG\n")
        self.assertEqual(len(trailer), 8 + 20)

    def test_trailer_keeps_the_whole_file_aligned(self):
        for offset in range(8):
            for text in ("a\n", "ab\n", "abc\n", "abcd\n"):
                self.assertEqual((offset + len(ic.build_trailer(text, offset))) % 4, 0)

    def test_roundtrip_and_checksum(self):
        initrd = b"cpio" * 3
        blob = initrd + ic.build_trailer('androidboot.x = "y"\n', len(initrd))
        self.assertEqual(ic.split_trailer(blob), (initrd, 'androidboot.x = "y"\n'))
        self.assertEqual(ic.split_trailer(initrd), (initrd, None))
        broken = bytearray(blob)
        broken[len(initrd)] ^= 1
        with self.assertRaises(ic.ImageError):
            ic.split_trailer(bytes(broken))
        with self.assertRaises(ic.ImageError):
            ic.split_trailer(struct.pack("<II", 999, 0) + ic.BOOTCONFIG_MAGIC)

    def test_text_from_a_file_or_a_trailer(self):
        self.assertEqual(ic.bootconfig_text(b"a = 1\r\nb = 2\0\0", "x"), "a = 1\nb = 2\n")
        self.assertEqual(ic.bootconfig_text(ic.build_trailer("a = 1\n"), "x"), "a = 1\n")
        with self.assertRaises(ic.ImageError):
            ic.bootconfig_text("café = 1\n".encode("latin-1"), "x")

    def test_extra_entries_and_defaults(self):
        text = ic.assemble_bootconfig(['androidboot.verifiedbootstate = "green"\n'], ["androidboot.k=v"], True)
        self.assertIn('androidboot.k = "v"\n', text)
        self.assertEqual(text.count("androidboot.verifiedbootstate"), 1)
        self.assertIn("androidboot.force_normal_boot", text)
        self.assertEqual(ic.assemble_bootconfig([], [], False), "")
        for bad in ("nokey", 'a="b"', "a b=c", "a=\x01"):
            with self.assertRaises(SystemExit):
                ic.assemble_bootconfig([], [bad], False)
        with self.assertRaises(ic.ImageError):
            ic.assemble_bootconfig(["a = 1\n" * 6000], [], False)


class KernelTest(unittest.TestCase):
    def test_raw_and_gzip(self):
        kernel = arm64_kernel()
        self.assertEqual(ic.kernel_image(kernel), kernel)
        self.assertEqual(ic.kernel_image(gzip.compress(kernel)), kernel)

    def test_lz4_legacy_with_a_match(self):
        kernel = arm64_kernel(64)
        block = lz4_literals(kernel[:14])
        self.assertEqual(ic.lz4_decompress(ic.LZ4_LEGACY + struct.pack("<I", len(block)) + block), kernel[:14])
        match = bytes([0x44]) + b"abcd" + struct.pack("<H", 4)
        out = ic.lz4_decompress(ic.LZ4_LEGACY + struct.pack("<I", len(match)) + match)
        self.assertEqual(out, b"abcdabcdabcd")
        overlap = bytes([0x14]) + b"a" + struct.pack("<H", 1)
        self.assertEqual(ic.lz4_decompress(ic.LZ4_LEGACY + struct.pack("<I", len(overlap)) + overlap), b"a" * 9)

    def test_lz4_legacy_kernel_is_unpacked(self):
        kernel = arm64_kernel(60)
        pieces = b""
        for start in range(0, len(kernel), 14):
            block = lz4_literals(kernel[start:start + 14])
            pieces += struct.pack("<I", len(block)) + block
        self.assertEqual(ic.kernel_image(ic.LZ4_LEGACY + pieces), kernel)

    def test_lz4_frame_with_stored_and_packed_blocks(self):
        packed = lz4_literals(b"hello")
        frame = ic.LZ4_FRAME + bytes([0x60, 0x40, 0]) + struct.pack("<I", len(packed)) + packed
        frame += struct.pack("<I", 0x80000000 | 3) + b"abc" + struct.pack("<I", 0)
        self.assertEqual(ic.lz4_decompress(frame), b"helloabc")

    def test_damaged_lz4_is_refused(self):
        with self.assertRaises(ic.ImageError):
            ic.lz4_decompress(ic.LZ4_LEGACY + struct.pack("<I", 4) + bytes([0x10, 0x61, 0x09, 0x00]))
        with self.assertRaises(ic.ImageError):
            ic.kernel_image(ic.LZ4_LEGACY + struct.pack("<I", 50) + b"\xf0")
        with self.assertRaises(ic.ImageError):
            ic.kernel_image(b"\x1f\x8bnot gzip")

    def test_x86_and_unknown_kernels(self):
        with self.assertRaises(ic.ImageError):
            ic.kernel_image(b"MZ" + bytes(1000))
        bzimage = bytearray(2000)
        bzimage[0x202:0x206] = b"HdrS"
        with self.assertRaises(ic.ImageError):
            ic.kernel_image(bytes(bzimage))
        with self.assertRaises(ic.ImageError):
            ic.kernel_image(b"random" * 20)
        self.assertEqual(ic.kernel_image(b"random" * 20, True), b"random" * 20)


class CmdlineTest(unittest.TestCase):
    def test_assembly(self):
        text = ic.assemble_cmdline("console=ttyS0 a=1", 'b="x y" a=1', "c=3", "hvc0", "cutf_cvm", True)
        self.assertEqual(text, 'console=hvc0 a=1 b="x y" c=3 androidboot.hardware=cutf_cvm bootconfig')

    def test_existing_hardware_and_no_bootconfig(self):
        text = ic.assemble_cmdline("androidboot.hardware=other", "", "", "hvc0", "cutf_cvm", False)
        self.assertEqual(text, "console=hvc0 androidboot.hardware=other")

    def test_too_long_is_refused(self):
        with self.assertRaises(ic.ImageError):
            ic.assemble_cmdline("x" * 1600, "", "", "hvc0", "cutf_cvm", False)


class ImportTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.cf, self.out = root / "cf", root / "payload"
        self.cf.mkdir()
        self.kernel = arm64_kernel(300)

    def tearDown(self):
        self.tmp.cleanup()

    def v4_tree(self):
        (self.cf / "boot.img").write_bytes(boot_image(4, gzip.compress(self.kernel), b"", "boot=1 console=ttyS0"))
        (self.cf / "init_boot.img").write_bytes(boot_image(4, b"", b"GENERIC!"))
        fragments = [(1, "platform", b"VENDOR1!"), (2, "recovery", b"RECOVERY"), (3, "dlkm", b"VENDOR2!")]
        config = b'androidboot.fromvendor = "yes"\n'
        (self.cf / "vendor_boot.img").write_bytes(vendor_boot_image(4, cmdline="vendor=1", fragments=fragments, bootconfig=config))
        (self.cf / "super.img").write_bytes(b"S" * 5000)
        (self.cf / "userdata.img").write_bytes(bytes(2_000_000) + b"U")

    def run_import(self, *extra, vrom=None):
        argv = [str(self.cf), str(self.out), "--name", "CF", "--android-version", "15", "--api-level", "35", *extra]
        if vrom:
            argv += ["--vrom", str(vrom)]
        return ic.import_cuttlefish(ic.parser().parse_args(argv))

    def test_v4_import(self):
        self.v4_tree()
        manifest = self.run_import("--display", "1080x2400@420")
        hv = manifest["hv"]
        self.assertIsNone(package_vrom.hv_problem(hv))
        self.assertEqual((self.out / "kernel").read_bytes(), self.kernel)
        self.assertEqual((self.out / "initrd.img").read_bytes(), b"VENDOR1!VENDOR2!GENERIC!")
        self.assertEqual(hv["kernel"], "kernel")
        self.assertEqual(hv["bootconfig"], "bootconfig")
        self.assertEqual(hv["disks"], [{"file": "super.img", "readOnly": True}])
        self.assertEqual(hv["userdata"], "userdata.img")
        self.assertEqual(hv["profile"], "cuttlefish")
        self.assertEqual(hv["display"], {"width": 1080, "height": 2400, "dpi": 420})
        self.assertEqual(hv["cmdline"], "console=hvc0 vendor=1 boot=1 androidboot.hardware=cutf_cvm bootconfig")
        text = (self.out / "bootconfig").read_text()
        self.assertTrue(text.startswith('androidboot.fromvendor = "yes"\n'))
        self.assertIn("androidboot.force_normal_boot", text)
        self.assertEqual(manifest["engines"], ["hv"])
        for name in ("kernel", "initrd.img", "bootconfig", "super.img", "userdata.img"):
            self.assertEqual(manifest["sha256"][name], hashlib.sha256((self.out / name).read_bytes()).hexdigest())
        self.assertEqual(json.loads((self.out / "manifest.json").read_text()), manifest)
        self.assertEqual((self.out / "userdata.img").stat().st_size, 2_000_001)

    def test_vrom_is_written(self):
        self.v4_tree()
        vrom = Path(self.tmp.name) / "cf.vrom"
        manifest = self.run_import("--no-userdata", vrom=vrom)
        with zipfile.ZipFile(vrom) as zf:
            packed = json.loads(zf.read("manifest.json"))
            self.assertEqual(set(zf.namelist()), {"manifest.json", "kernel", "initrd.img", "bootconfig", "super.img"})
            self.assertEqual(zf.read("initrd.img"), b"VENDOR1!VENDOR2!GENERIC!")
        self.assertEqual(packed["hv"], manifest["hv"])
        self.assertEqual(packed["sha256"], manifest["sha256"])
        self.assertFalse((self.out / "userdata.img").exists())

    def test_embedded_bootconfig(self):
        self.v4_tree()
        manifest = self.run_import("--embed-bootconfig", "--no-defaults")
        self.assertNotIn("bootconfig", manifest["hv"])
        self.assertFalse((self.out / "bootconfig").exists())
        initrd, text = ic.split_trailer((self.out / "initrd.img").read_bytes())
        self.assertEqual(initrd, b"VENDOR1!VENDOR2!GENERIC!")
        self.assertEqual(text, 'androidboot.fromvendor = "yes"\n')
        self.assertTrue(manifest["hv"]["cmdline"].endswith("bootconfig"))

    def test_no_bootconfig_at_all(self):
        self.v4_tree()
        (self.cf / "vendor_boot.img").write_bytes(vendor_boot_image(4, fragments=[(1, "p", b"VENDOR1!")]))
        manifest = self.run_import("--no-defaults")
        self.assertNotIn("bootconfig", manifest["hv"])
        self.assertNotIn("bootconfig", manifest["hv"]["cmdline"].split())

    def test_bootconfig_files_next_to_the_images(self):
        self.v4_tree()
        (self.cf / "vendor-bootconfig").write_text('androidboot.file1 = "a"\n')
        (self.cf / "bootconfig").write_text('androidboot.file2 = "b"')
        self.run_import("--bootconfig-add", "androidboot.cli=c")
        text = (self.out / "bootconfig").read_text()
        self.assertLess(text.index("fromvendor"), text.index("file1"))
        self.assertLess(text.index("file1"), text.index("file2"))
        self.assertLess(text.index("file2"), text.index("androidboot.cli"))

    def test_v3_import_with_separate_system_images(self):
        (self.cf / "boot.img").write_bytes(boot_image(3, self.kernel, b"BOOTRD!!", "console=ttyAMA0"))
        (self.cf / "vendor_boot.img").write_bytes(vendor_boot_image(3, b"VENDORRD"))
        for name in ("system.img", "vendor.img", "product.img"):
            (self.cf / name).write_bytes(name.encode())
        manifest = self.run_import("--disk", "system.img:rw", "--disk", "vendor.img", "--gpu", "none", "--hardware", "cutf_ivsh")
        self.assertEqual((self.out / "initrd.img").read_bytes(), b"VENDORRDBOOTRD!!")
        self.assertEqual(manifest["hv"]["disks"], [{"file": "system.img", "readOnly": False}, {"file": "vendor.img", "readOnly": True}])
        self.assertEqual(manifest["hv"]["gpu"], "none")
        self.assertIn("androidboot.hardware=cutf_ivsh", manifest["hv"]["cmdline"])
        self.assertFalse((self.out / "product.img").exists())
        self.assertNotIn("userdata", " ".join(manifest["sha256"]))

    def test_default_disks_without_super(self):
        self.v4_tree()
        (self.cf / "super.img").unlink()
        for name in ("system.img", "vendor.img", "product.img", "odm.img"):
            (self.cf / name).write_bytes(b"x")
        manifest = self.run_import()
        self.assertEqual([d["file"] for d in manifest["hv"]["disks"]], ["system.img", "vendor.img", "product.img", "odm.img"])

    def test_extra_dlkm_disks_follow_super(self):
        self.v4_tree()
        (self.cf / "vendor_dlkm.img").write_bytes(b"d")
        self.assertEqual([d["file"] for d in self.run_import()["hv"]["disks"]], ["super.img", "vendor_dlkm.img"])

    def test_android_sparse_images_are_expanded(self):
        self.v4_tree()
        block = 4096
        body = struct.pack("<2H2I", package_vrom.CHUNK_RAW, 0, 1, 12 + block) + b"Z" * block
        body += struct.pack("<2H2I", package_vrom.CHUNK_DONT_CARE, 0, 3, 12)
        (self.cf / "super.img").write_bytes(struct.pack("<I4H4I", package_vrom.SPARSE_MAGIC, 1, 0, 28, 12, block, 4, 2, 0) + body)
        self.run_import()
        self.assertEqual((self.out / "super.img").read_bytes(), b"Z" * block + bytes(3 * block))

    def test_errors(self):
        with self.assertRaises(ic.ImageError):
            self.run_import()
        self.v4_tree()
        (self.cf / "super.img").unlink()
        with self.assertRaises(ic.ImageError):
            self.run_import()
        (self.cf / "super.img").write_bytes(b"S")
        with self.assertRaises(ic.ImageError):
            self.run_import("--disk", "missing.img")
        with self.assertRaises(SystemExit):
            self.run_import("--disk", "../super.img")
        (self.cf / "boot.img").write_bytes(boot_image(4, b"MZ" + bytes(500)))
        with self.assertRaises(ic.ImageError):
            self.run_import()
        (self.cf / "boot.img").write_bytes(boot_image(4, self.kernel))
        (self.cf / "init_boot.img").write_bytes(boot_image(4, b""))
        (self.cf / "vendor_boot.img").unlink()
        with self.assertRaises(ic.ImageError):
            self.run_import()
        with self.assertRaises(ic.ImageError):
            ic.import_cuttlefish(ic.parser().parse_args([str(self.cf), str(self.cf), "--name", "n", "--android-version", "1", "--api-level", "1"]))

    def test_command_line(self):
        self.v4_tree()
        script = HERE / "import_cuttlefish.py"
        vrom = Path(self.tmp.name) / "cli.vrom"
        done = subprocess.run(
            [sys.executable, "-I", str(script), str(self.cf), str(self.out), "--name", "CLI", "--android-version", "16",
             "--api-level", "36", "--vrom", str(vrom), "--compress"],
            capture_output=True, text=True,
        )
        self.assertEqual(done.returncode, 0, done.stderr)
        with zipfile.ZipFile(vrom) as zf:
            self.assertEqual(json.loads(zf.read("manifest.json"))["displayName"], "CLI")
        bad = subprocess.run([sys.executable, "-I", str(script), str(self.cf / "nope"), str(self.out), "--name", "x",
                              "--android-version", "1", "--api-level", "1"], capture_output=True, text=True)
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("boot.img is missing", bad.stderr)


if __name__ == "__main__":
    unittest.main()
