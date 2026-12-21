import hashlib
import json
import struct
import tempfile
import unittest
import zipfile
from pathlib import Path

import package_vrom


def sparse_image(chunks, block=4096):
    """Builds an Android sparse image from (kind, payload, blocks) tuples."""
    body, total = b"", 0
    for kind, payload, blocks in chunks:
        body += struct.pack("<2H2I", kind, 0, blocks, 12 + len(payload)) + payload
        total += blocks
    return struct.pack("<I4H4I", package_vrom.SPARSE_MAGIC, 1, 0, 28, 12, block, total, len(chunks), 0) + body


class PackageVromTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.src = Path(self.tmp.name) / "images"
        self.src.mkdir()
        for name in ("ramdisk.img", "system.img", "vendor.img", "kernel", "initrd.img", "bootconfig"):
            (self.src / name).write_bytes(name.encode() * 10)
        self.out = Path(self.tmp.name) / "rom.vrom"

    def tearDown(self):
        self.tmp.cleanup()

    def run_build(self, *extra):
        args = package_vrom.parser().parse_args(
            [str(self.src), str(self.out), "--name", "T", "--android-version", "14", "--api-level", "34", *extra]
        )
        package_vrom.build(args)
        with zipfile.ZipFile(self.out) as zf:
            return json.loads(zf.read("manifest.json")), set(zf.namelist())

    def test_container_rom_has_no_hv_section(self):
        manifest, names = self.run_build()
        self.assertNotIn("hv", manifest)
        self.assertNotIn("engines", manifest)
        self.assertEqual(names, {"manifest.json", "ramdisk.img", "system.img", "vendor.img"})

    def test_hv_profile_defaults(self):
        manifest, names = self.run_build("--hv-kernel", "kernel")
        hv = manifest["hv"]
        self.assertEqual(hv["arch"], "aarch64")
        self.assertEqual(hv["kernel"], "kernel")
        self.assertEqual(hv["initrd"], "initrd.img")
        self.assertEqual(hv["cmdline"], "console=hvc0 androidboot.hardware=cutf_cvm")
        self.assertEqual(hv["profile"], "cuttlefish")
        self.assertEqual(hv["gpu"], "auto")
        self.assertEqual(hv["userdata"], "userdata.img")
        self.assertEqual(hv["minHostApi"], 34)
        self.assertEqual([d["file"] for d in hv["disks"]], ["system.img", "vendor.img"])
        self.assertTrue(all(d["readOnly"] for d in hv["disks"]))
        self.assertNotIn("bootconfig", hv)
        self.assertNotIn("display", hv)
        self.assertEqual(manifest["engines"], ["container", "hv"])
        self.assertTrue({"kernel", "initrd.img"} <= names)
        self.assertEqual(manifest["sha256"]["kernel"], hashlib.sha256(b"kernel" * 10).hexdigest())

    def test_hv_only_rom_does_not_need_container_files(self):
        (self.src / "ramdisk.img").unlink()
        manifest, names = self.run_build("--hv-kernel", "kernel", "--engines", "hv", "--hv-initrd", "")
        self.assertEqual(manifest["engines"], ["hv"])
        self.assertEqual(manifest["hv"]["initrd"], "")
        self.assertNotIn("initrd.img", names)

    def test_hv_only_default_when_no_container_payload(self):
        (self.src / "ramdisk.img").unlink()
        self.assertEqual(self.run_build("--hv-kernel", "kernel")[0]["engines"], ["hv"])

    def test_super_image_is_the_default_disk(self):
        (self.src / "super.img").write_bytes(b"super")
        manifest, _ = self.run_build("--hv-kernel", "kernel", "--engines", "hv")
        self.assertEqual(manifest["hv"]["disks"], [{"file": "super.img", "readOnly": True}])

    def test_full_hv_options(self):
        (self.src / "userdata.img").write_bytes(b"u")
        manifest, names = self.run_build(
            "--hv-kernel", "kernel", "--hv-bootconfig", "bootconfig", "--hv-cmdline", "console=hvc0 quiet",
            "--hv-disk", "system.img:ro", "--hv-disk", "vendor.img:rw", "--hv-profile", "generic",
            "--hv-display", "1080x2400@420", "--hv-gpu", "gfxstream", "--hv-min-host-api", "35",
        )
        hv = manifest["hv"]
        self.assertEqual([d["readOnly"] for d in hv["disks"]], [True, False])
        self.assertEqual(hv["bootconfig"], "bootconfig")
        self.assertEqual(hv["cmdline"], "console=hvc0 quiet")
        self.assertEqual(hv["profile"], "generic")
        self.assertEqual(hv["display"], {"width": 1080, "height": 2400, "dpi": 420})
        self.assertEqual(hv["gpu"], "gfxstream")
        self.assertEqual(hv["minHostApi"], 35)
        self.assertIsNone(package_vrom.hv_problem(hv))
        self.assertTrue({"bootconfig", "userdata.img"} <= names)
        self.assertIn("userdata.img", manifest["sha256"])

    def test_unsafe_names_are_refused(self):
        for bad in ("../kernel", "a/b", "k,ernel", "..", "kernel\n", "a..b"):
            with self.assertRaises(SystemExit):
                self.run_build("--hv-kernel", bad)

    def test_hv_needs_a_kernel(self):
        for engines in ("hv", "both"):
            with self.assertRaises(SystemExit):
                self.run_build("--engines", engines)
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--engines", "container")

    def test_bad_cmdline_is_refused(self):
        for bad in ("bad\nline", "café", "x" * 1537):
            with self.assertRaises(SystemExit):
                self.run_build("--hv-kernel", "kernel", "--hv-cmdline", bad)
        self.run_build("--hv-kernel", "kernel", "--hv-cmdline", "x" * 1536)

    def test_bad_disks_are_refused(self):
        for specs in (["system.img:cdrom"], ["system.img", "system.img:rw"], ["nodisk.img"], ["../system.img"]):
            with self.assertRaises(SystemExit):
                self.run_build("--hv-kernel", "kernel", *[x for s in specs for x in ("--hv-disk", s)])

    def test_disk_limit(self):
        for i in range(9):
            (self.src / f"d{i}.img").write_bytes(b"x")
        disks = [x for i in range(9) for x in ("--hv-disk", f"d{i}.img")]
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", *disks)
        self.run_build("--hv-kernel", "kernel", *disks[:16])

    def test_no_disk_at_all_is_refused(self):
        for name in ("system.img", "vendor.img"):
            (self.src / name).unlink()
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--engines", "hv")

    def test_files_must_be_different(self):
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--hv-initrd", "kernel")
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--hv-userdata", "system.img")
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--hv-bootconfig", "initrd.img")
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--hv-disk", "kernel")

    def test_display_limits(self):
        for bad in ("100x2400@420", "1080x5000@420", "1080x2400@79", "1080x2400@801", "1080x2400", "axb@c"):
            with self.assertRaises(SystemExit):
                self.run_build("--hv-kernel", "kernel", "--hv-display", bad)
        manifest, _ = self.run_build("--hv-kernel", "kernel", "--hv-display", "240x4096@800")
        self.assertEqual(manifest["hv"]["display"], {"width": 240, "height": 4096, "dpi": 800})

    def test_min_host_api_limits(self):
        for bad in ("20", "100"):
            with self.assertRaises(SystemExit):
                self.run_build("--hv-kernel", "kernel", "--hv-min-host-api", bad)

    def test_hv_is_arm64_only(self):
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--abis", "x86_64")

    def test_missing_files_are_refused(self):
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "nokernel")
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--hv-bootconfig", "nobootconfig")

    def test_hv_problem_mirrors_the_app_rules(self):
        good = {"arch": "arm64", "kernel": "kernel", "disks": [{"file": "super.img"}]}
        self.assertIsNone(package_vrom.hv_problem(good))
        self.assertIsNotNone(package_vrom.hv_problem(None))
        for key, value in (
            ("arch", "x86_64"), ("kernel", "a/b"), ("initrd", "a b"), ("cmdline", "\t"), ("bootconfig", ".."),
            ("disks", []), ("userdata", "super.img"), ("profile", "pc"), ("gpu", "vulkan"), ("display", {"width": 1}),
            ("display", "big"), ("minHostApi", True), ("minHostApi", "34"),
        ):
            self.assertIsNotNone(package_vrom.hv_problem({**good, key: value}), key)
        self.assertIsNotNone(package_vrom.hv_problem({**good, "disks": [{"file": "a"}, {"file": "a"}]}))
        self.assertIsNotNone(package_vrom.hv_problem({**good, "disks": [{"file": "super.img", "readOnly": "yes"}]}))

    def test_android_sparse_disks_are_expanded(self):
        block = 4096
        image = sparse_image([
            (package_vrom.CHUNK_RAW, b"A" * block, 1),
            (package_vrom.CHUNK_DONT_CARE, b"", 2),
            (package_vrom.CHUNK_FILL, b"\x01\x02\x03\x04", 1),
            (package_vrom.CHUNK_CRC, b"\0\0\0\0", 0),
        ])
        (self.src / "system.img").write_bytes(image)
        manifest, _ = self.run_build("--hv-kernel", "kernel", "--engines", "hv")
        expected = b"A" * block + bytes(2 * block) + b"\x01\x02\x03\x04" * (block // 4)
        with zipfile.ZipFile(self.out) as zf:
            self.assertEqual(zf.read("system.img"), expected)
        self.assertEqual(manifest["sha256"]["system.img"], hashlib.sha256(expected).hexdigest())

    def test_damaged_sparse_image_is_refused(self):
        image = sparse_image([(package_vrom.CHUNK_RAW, b"A" * 4096, 1)])
        (self.src / "system.img").write_bytes(image[:-100])
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--engines", "hv")

    def test_userdata_seed_is_small_in_the_zip(self):
        manifest, names = self.run_build("--hv-kernel", "kernel", "--hv-userdata-size", "64")
        self.assertIn("userdata.img", names)
        self.assertEqual(manifest["sha256"]["userdata.img"], hashlib.sha256(bytes(64 << 20)).hexdigest())
        with zipfile.ZipFile(self.out) as zf:
            info = zf.getinfo("userdata.img")
            self.assertEqual(info.file_size, 64 << 20)
            self.assertLess(info.compress_size, 200_000)
        with self.assertRaises(SystemExit):
            self.run_build("--hv-kernel", "kernel", "--hv-userdata-size", "4096")

    def test_existing_userdata_wins_over_the_seed(self):
        (self.src / "userdata.img").write_bytes(b"real")
        manifest, _ = self.run_build("--hv-kernel", "kernel", "--hv-userdata-size", "64")
        with zipfile.ZipFile(self.out) as zf:
            self.assertEqual(zf.read("userdata.img"), b"real")

    def test_disks_can_be_compressed(self):
        (self.src / "super.img").write_bytes(b"\0" * 1_000_000)
        manifest, names = self.run_build("--hv-kernel", "kernel", "--engines", "hv", "--hv-disk", "super.img:rw", "--compress")
        self.assertEqual(manifest["hv"]["disks"], [{"file": "super.img", "readOnly": False}])
        with zipfile.ZipFile(self.out) as zf:
            self.assertEqual(zf.getinfo("super.img").compress_type, zipfile.ZIP_DEFLATED)
            self.assertLess(zf.getinfo("super.img").compress_size, 10_000)
            self.assertEqual(len(zf.read("super.img")), 1_000_000)

    def test_files_are_stored_unless_compress_is_given(self):
        self.run_build()
        with zipfile.ZipFile(self.out) as zf:
            self.assertEqual(zf.getinfo("system.img").compress_type, zipfile.ZIP_STORED)

    def test_abi_section_is_absent_by_default(self):
        manifest, _ = self.run_build()
        self.assertNotIn("abi", manifest)
        self.assertEqual(manifest["supportedAbis"], ["arm64-v8a"])

    def test_abi_section_with_native_and_bridge(self):
        manifest, _ = self.run_build(
            "--abis", "arm64-v8a", "armeabi-v7a", "armeabi", "x86_64", "x86",
            "--abi-native", "arm64-v8a", "armeabi-v7a", "armeabi", "--abi-bridge-isas", "x86_64", "x86", "arm",
        )
        self.assertEqual(
            manifest["abi"],
            {"native": ["arm64-v8a", "armeabi-v7a", "armeabi"], "bridge": {"provider": "vinex", "isas": ["x86_64", "x86", "arm"]}},
        )
        self.assertEqual(manifest["supportedAbis"], ["arm64-v8a", "armeabi-v7a", "armeabi", "x86_64", "x86"])

    def test_abi_native_alone_writes_no_bridge(self):
        manifest, _ = self.run_build("--abis", "arm64-v8a", "armeabi-v7a", "--abi-native", "arm64-v8a", "armeabi-v7a")
        self.assertEqual(manifest["abi"], {"native": ["arm64-v8a", "armeabi-v7a"]})

    def test_bridge_alone_derives_native_from_abis(self):
        manifest, _ = self.run_build("--abis", "arm64-v8a", "x86_64", "--abi-bridge-isas", "x86_64", "--abi-bridge-provider", "vinex2")
        self.assertEqual(manifest["abi"], {"native": ["arm64-v8a"], "bridge": {"provider": "vinex2", "isas": ["x86_64"]}})

    def test_bridged_abis_are_accepted_in_abis_and_unlisted_ones_are_not(self):
        self.run_build("--abis", "arm64-v8a", "armeabi", "--abi-bridge-isas", "arm")
        with self.assertRaises(SystemExit):
            self.run_build("--abis", "arm64-v8a", "armeabi", "x86", "--abi-native", "arm64-v8a", "--abi-bridge-isas", "arm")
        with self.assertRaises(SystemExit):
            self.run_build("--abis", "arm64-v8a", "x86", "--abi-native", "arm64-v8a")

    def test_every_native_abi_must_be_in_abis(self):
        with self.assertRaises(SystemExit):
            self.run_build("--abis", "arm64-v8a", "--abi-native", "arm64-v8a", "armeabi-v7a")

    def test_bad_abi_input_is_refused(self):
        bad = [
            ("--abi-native", "mips"),
            ("--abi-native", "arm64-v8a", "arm64-v8a"),
            ("--abi-bridge-isas", "arm64-v8a"),
            ("--abi-bridge-isas", "x86", "x86"),
            ("--abi-bridge-isas", "arm64", "arm", "x86_64", "x86", "arm"),
            ("--abi-bridge-isas", "x86", "--abi-bridge-provider", "Vinex"),
            ("--abi-bridge-isas", "x86", "--abi-bridge-provider", ""),
            ("--abi-bridge-isas", "x86", "--abi-bridge-provider", "a" * 17),
            ("--abi-bridge-isas", "x86", "--abi-bridge-provider", "vi nex"),
            ("--abi-bridge-provider", "vinex"),
        ]
        for extra in bad:
            with self.subTest(extra=extra), self.assertRaises(SystemExit):
                self.run_build("--abis", "arm64-v8a", "x86", *extra)

    def test_abis_must_be_known_and_few(self):
        with self.assertRaises(SystemExit):
            self.run_build("--abis", "arm64-v8a", "mips")
        with self.assertRaises(SystemExit):
            self.run_build("--abis", "arm64-v8a", "arm64-v8a")

    def test_a_bridge_where_everything_is_translated_needs_native(self):
        with self.assertRaises(SystemExit):
            self.run_build("--abis", "x86_64", "--abi-bridge-isas", "x86_64")

    def test_abi_section_passes_the_same_check_as_the_app(self):
        manifest, _ = self.run_build("--abis", "arm64-v8a", "x86_64", "--abi-bridge-isas", "x86_64")
        self.assertIsNone(package_vrom.abi_problem(manifest["abi"], manifest["supportedAbis"]))
        self.assertIsNotNone(package_vrom.abi_problem({"bridge": {"provider": "vinex", "isas": []}}, ["arm64-v8a"]))
        self.assertIsNotNone(package_vrom.abi_problem({"bridge": None}, ["arm64-v8a"]))
        self.assertIsNotNone(package_vrom.abi_problem({"native": []}, ["arm64-v8a"]))

    def test_abi_section_works_with_an_hv_profile(self):
        manifest, _ = self.run_build("--hv-kernel", "kernel", "--abis", "arm64-v8a", "x86", "--abi-bridge-isas", "x86")
        self.assertEqual(manifest["abi"]["native"], ["arm64-v8a"])
        self.assertIn("hv", manifest)

    def test_container_rom_needs_its_files(self):
        (self.src / "ramdisk.img").unlink()
        with self.assertRaises(SystemExit):
            self.run_build()


if __name__ == "__main__":
    unittest.main()
