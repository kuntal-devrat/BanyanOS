import hashlib
import json
import tempfile
import unittest
import zipfile
from pathlib import Path

import generate_manifest as gm


def write_vrom(folder: Path, name: str, internal: dict) -> Path:
    path = folder / name
    with zipfile.ZipFile(path, "w") as zf:
        zf.writestr("manifest.json", json.dumps(internal))
        zf.writestr("system.img", b"payload")
    return path


BASE = {"displayName": "Android 7.1.2", "androidVersion": "7.1.2", "apiLevel": 25, "supportedAbis": ["arm64-v8a"]}


class GenerateManifestTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_default_link_is_the_sourceforge_download_redirect(self):
        path = write_vrom(self.dir, "vine-rom-7.vrom", BASE)
        entry = gm.build_entry(path, None, 26)
        self.assertEqual(entry["downloadUrl"], "https://sourceforge.net/projects/vineos-android-roms/files/vine-rom-7.vrom/download")

    def test_other_project_and_base_url(self):
        path = write_vrom(self.dir, "a b.vrom", BASE)
        self.assertEqual(gm.build_entry(path, None, 26, "other")["downloadUrl"], "https://sourceforge.net/projects/other/files/a%20b.vrom/download")
        self.assertEqual(gm.build_entry(path, "https://example.org/roms/", 26)["downloadUrl"], "https://example.org/roms/a%20b.vrom")

    def test_hash_and_size_are_of_the_whole_file(self):
        path = write_vrom(self.dir, "vine-rom-7.vrom", BASE)
        entry = gm.build_entry(path, None, 26)
        self.assertEqual(entry["sha256"], hashlib.sha256(path.read_bytes()).hexdigest())
        self.assertEqual(entry["sizeBytes"], path.stat().st_size)

    def test_engines_follow_the_hv_section(self):
        self.assertEqual(gm.build_entry(write_vrom(self.dir, "c.vrom", BASE), None, 26)["engines"], ["container"])
        self.assertEqual(gm.build_entry(write_vrom(self.dir, "h.vrom", {**BASE, "hv": {}}), None, 26)["engines"], ["container", "hv"])
        self.assertEqual(gm.build_entry(write_vrom(self.dir, "e.vrom", {**BASE, "engines": ["hv"]}), None, 26)["engines"], ["hv"])

    def test_abi_section_becomes_store_fields(self):
        abi = {"native": ["arm64-v8a"], "bridge": {"provider": "vinex", "isas": ["arm", "x86_64"]}}
        entry = gm.build_entry(write_vrom(self.dir, "x.vrom", {**BASE, "abi": abi}), None, 26)
        self.assertEqual(entry["abiNative"], ["arm64-v8a"])
        self.assertEqual(entry["bridgeIsas"], ["arm", "x86_64"])
        plain = gm.build_entry(write_vrom(self.dir, "p.vrom", BASE), None, 26)
        self.assertNotIn("abiNative", plain)
        self.assertNotIn("bridgeIsas", plain)

    def test_missing_field_is_rejected(self):
        broken = {k: v for k, v in BASE.items() if k != "apiLevel"}
        with self.assertRaises(ValueError):
            gm.build_entry(write_vrom(self.dir, "m.vrom", broken), None, 26)


if __name__ == "__main__":
    unittest.main()
