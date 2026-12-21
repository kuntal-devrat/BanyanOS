#!/usr/bin/env python3
"""Download and verify Google's official Android 4.4.4 (API 19) armeabi-v7a system image.

Why armeabi-v7a instead of android-x86-4.4-r5.iso?
- 3x smaller (~152 MB vs 441 MB).
- No x86 PC BIOS / SeaBIOS / Linux 3.18 kernel / BAR0 VGA issues.
- Designed to run directly on Banyan Engine + Dynarmic ARM32->ARM64 JIT (or native AArch32).
"""

from __future__ import annotations

import argparse
import hashlib
import shutil
import tempfile
import urllib.request
import zipfile
from pathlib import Path

ANDROID_19_ARMV7A_URL = "https://dl.google.com/android/repository/sys-img/android/armeabi-v7a-19_r05.zip"
ANDROID_19_ARMV7A_SHA1 = "d1a5fd4f2e1c013c3d3d9bfe7e9db908c3ed56fa"
ANDROID_19_ARMV7A_SIZE = 159_871_567


def sha1_file(path: Path) -> str:
    h = hashlib.sha1()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def extract_system_img(zip_path: Path, out_dir: Path) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path) as zf:
        matches = [n for n in zf.namelist() if n.endswith("/system.img") or n == "system.img"]
        if not matches:
            raise FileNotFoundError(f"No system.img found inside {zip_path.name}")
        member = matches[0]
        dest = out_dir / "system.img"
        with zf.open(member) as src, dest.open("wb") as out:
            shutil.copyfileobj(src, out)
        return dest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path, default=Path("build/android4-armv7a"))
    parser.add_argument("--url", default=ANDROID_19_ARMV7A_URL)
    parser.add_argument("--sha1", default=ANDROID_19_ARMV7A_SHA1)
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()

    if args.dry_run:
        print(f"Would fetch: {args.url} ({ANDROID_19_ARMV7A_SIZE / 1024 / 1024:.1f} MB, sha1={args.sha1})")
        return 0

    with tempfile.TemporaryDirectory(prefix="banyan-a4-") as td:
        zpath = Path(td) / "armeabi-v7a-19_r05.zip"
        print(f"Downloading {args.url} ...")
        req = urllib.request.Request(args.url, headers={"User-Agent": "BanyanOS-Fetcher/1.0"})
        with urllib.request.urlopen(req, timeout=180) as resp, zpath.open("wb") as out:
            shutil.copyfileobj(resp, out)
        actual = sha1_file(zpath)
        if args.sha1 and actual.lower() != args.sha1.lower():
            raise ValueError(f"SHA-1 mismatch: {actual} != {args.sha1}")
        img = extract_system_img(zpath, args.out_dir)
        print(f"Verified SHA-1 and extracted {img} ({img.stat().st_size / 1024 / 1024:.1f} MB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
