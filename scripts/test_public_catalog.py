#!/usr/bin/env python3
"""Lightweight schema tests for rom/public_catalog.json."""

import json
import re
import unittest
from pathlib import Path

CATALOG_PATH = Path(__file__).resolve().parent.parent / "rom" / "public_catalog.json"
HEX64 = re.compile(r"^[0-9a-f]{64}$")
ALLOWED_OS_TYPES = {
    "android",
    "android_legacy",
    "windows_app",
    "windows_os",
    "steamos_client",
    "steamos_os",
}


class PublicCatalogTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.catalog = json.loads(CATALOG_PATH.read_text(encoding="utf-8"))

    def test_top_level_structure(self) -> None:
        self.assertEqual(self.catalog["version"], 1)
        self.assertIsInstance(self.catalog["components"], list)
        self.assertIsInstance(self.catalog["images"], list)
        self.assertGreaterEqual(len(self.catalog["components"]), 4)

    def test_verified_components_have_valid_sha256_and_https_url(self) -> None:
        seen_ids = set()
        for entry in self.catalog["components"]:
            cid = entry["id"]
            self.assertNotIn(cid, seen_ids)
            seen_ids.add(cid)
            self.assertTrue(entry["url"].startswith("https://"), f"{cid}: non-HTTPS url")
            for os_type in entry["osTypes"]:
                self.assertIn(os_type, ALLOWED_OS_TYPES)
            if entry["checksumStatus"] == "verified_github_digest":
                self.assertRegex(entry["sha256"], HEX64, f"{cid}: invalid sha256")
                self.assertGreater(entry["sizeBytes"], 0, f"{cid}: sizeBytes must be > 0")

    def test_images_cover_required_os_types_and_exclude_proprietary_urls(self) -> None:
        by_os = {img["osType"]: img for img in self.catalog["images"]}
        for required in ("android_legacy", "windows_os", "steamos_os", "android"):
            self.assertIn(required, by_os)

        # Ensure proprietary OS entries never hardcode direct ISO download URLs.
        self.assertEqual(by_os["windows_os"]["url"], "")
        self.assertEqual(by_os["steamos_os"]["url"], "")
        self.assertTrue(by_os["windows_os"]["requiresUserImport"])
        self.assertTrue(by_os["steamos_os"]["requiresUserImport"])
        self.assertTrue(by_os["android_legacy"]["url"].startswith("https://"))


if __name__ == "__main__":
    unittest.main()
