#!/usr/bin/env python3
"""Generate the VineOS ROM store manifest.json from a directory of .vrom files."""

import argparse
import hashlib
import json
import re
import sys
import zipfile
from pathlib import Path
from urllib.parse import quote

CHUNK_SIZE = 1024 * 1024
SOURCEFORGE_PROJECT = "vineos-android-roms"


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(CHUNK_SIZE):
            digest.update(chunk)
    return digest.hexdigest()


def read_internal_manifest(vrom_path: Path) -> dict:
    with zipfile.ZipFile(vrom_path) as zf:
        with zf.open("manifest.json") as f:
            return json.load(f)


def slugify(name: str) -> str:
    slug = re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")
    return slug or "rom"


def download_url(file_name: str, base_url: str | None, project: str) -> str:
    """The SourceForge download link redirects to a mirror, a custom base URL is joined as a plain path."""
    if base_url:
        return f"{base_url.rstrip('/')}/{quote(file_name)}"
    return f"https://sourceforge.net/projects/{project}/files/{quote(file_name)}/download"


def abi_fields(internal: dict) -> dict:
    """abiNative and bridgeIsas from the .vrom's abi section, left out when the ROM has none."""
    abi = internal.get("abi") if isinstance(internal.get("abi"), dict) else {}
    bridge = abi.get("bridge") if isinstance(abi.get("bridge"), dict) else {}
    fields = {}
    if abi.get("native"):
        fields["abiNative"] = abi["native"]
    if bridge.get("isas"):
        fields["bridgeIsas"] = bridge["isas"]
    return fields


def build_entry(vrom_path: Path, base_url: str | None, min_host_api_level: int, project: str = SOURCEFORGE_PROJECT) -> dict:
    internal = read_internal_manifest(vrom_path)
    required = ["displayName", "androidVersion", "apiLevel", "supportedAbis"]
    missing = [k for k in required if k not in internal]
    if missing:
        raise ValueError(f"{vrom_path.name}: internal manifest.json missing {missing}")

    file_id = slugify(vrom_path.stem)
    size_bytes = vrom_path.stat().st_size
    print(f"  hashing {vrom_path.name} ({size_bytes / 1_000_000:.0f} MB)...", file=sys.stderr)
    sha256 = sha256_of(vrom_path)

    entry = {
        "id": file_id,
        "displayName": internal["displayName"],
        "androidVersion": internal["androidVersion"],
        "apiLevel": internal["apiLevel"],
        "description": internal.get("description", ""),
        "downloadUrl": download_url(vrom_path.name, base_url, project),
        "sha256": sha256,
        "sizeBytes": size_bytes,
        "minHostApiLevel": internal.get("minHostApiLevel", min_host_api_level),
        "supportedAbis": internal["supportedAbis"],
        "has32BitSupport": internal.get("has32BitSupport", False),
        "releaseDate": internal.get("releaseDate", ""),
        "engines": internal.get("engines") or (["container", "hv"] if "hv" in internal else ["container"]),
    }
    entry.update(abi_fields(internal))
    return entry


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--roms-dir", required=True, type=Path, help="Directory containing .vrom files")
    parser.add_argument("--output", required=True, type=Path, help="Where to write manifest.json")
    parser.add_argument("--sourceforge-project", default=SOURCEFORGE_PROJECT, help=f"SourceForge project the files are uploaded to, default {SOURCEFORGE_PROJECT}")
    parser.add_argument("--base-url", help="Public base URL of another host, replaces the SourceForge links")
    parser.add_argument("--min-host-api-level", type=int, default=26)
    args = parser.parse_args()

    vrom_files = sorted(args.roms_dir.glob("*.vrom"))
    if not vrom_files:
        print(f"No .vrom files found in {args.roms_dir}", file=sys.stderr)
        return 1

    roms = []
    for vrom_path in vrom_files:
        try:
            roms.append(build_entry(vrom_path, args.base_url, args.min_host_api_level, args.sourceforge_project))
        except (KeyError, ValueError, zipfile.BadZipFile) as e:
            print(f"  SKIPPING {vrom_path.name}: {e}", file=sys.stderr)

    manifest = {"version": 1, "roms": roms}
    args.output.write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Wrote {args.output} with {len(roms)} ROM(s)", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
