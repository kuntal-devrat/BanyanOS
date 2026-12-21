#!/usr/bin/env python3
"""Fetch, recursively resolve, and patchelf Termux aarch64 rootless runtime binaries for VineOS.

Stages into:
  - app/src/main/jniLibs/arm64-v8a/libproot.so
  - app/src/main/jniLibs/arm64-v8a/libqemu_system_i386.so
  - app/src/main/jniLibs/arm64-v8a/libqemu_system_x86_64.so (with --include-x86-64)
  - app/src/main/jniLibs/arm64-v8a/lib*.so (unversioned SONAMEs, RPATH=$ORIGIN)
  - app/src/main/assets/qemu/*.bin (QEMU BIOS/VGA ROMs)
"""

from __future__ import annotations

import argparse
import hashlib
import re
import shutil
import subprocess
import tempfile
import urllib.request
from pathlib import Path

DEFAULT_MIRROR = "https://packages-cf.termux.dev/apt/termux-main"
INDEX_PATH = "dists/stable/main/binary-aarch64/Packages"

ROOT_PACKAGES = [
    "proot",
    "qemu-common",
    "qemu-system-i386-headless",
]

BIN_RENAMES = {
    "proot": "libproot.so",
    "qemu-system-i386": "libqemu_system_i386.so",
    "qemu-system-x86_64": "libqemu_system_x86_64.so",
}

KEEP_BIOS = {
    "bios-256k.bin",
    "bios.bin",
    "vgabios-stdvga.bin",
    "vgabios-cirrus.bin",
    "vgabios-virtio.bin",
    "kvmvapic.bin",
    "linuxboot_dma.bin",
}

VERSIONED_SO = re.compile(r"^(lib[^/]+?\.so)\.[0-9].*$")
SYSTEM_LIBS = {
    "libc.so",
    "libm.so",
    "libdl.so",
    "liblog.so",
    "libandroid.so",
    "libz.so",
    "libOpenSLES.so",
    "libEGL.so",
    "libGLESv2.so",
    "libGLESv3.so",
    "libvulkan.so",
    "libjnigraphics.so",
    "libmediandk.so",
    "libaaudio.so",
}


def parse_packages_index(text: str) -> dict[str, dict[str, str]]:
    packages: dict[str, dict[str, str]] = {}
    current: dict[str, str] = {}
    for line in text.splitlines():
        if not line.strip():
            name = current.get("Package")
            if name:
                packages[name] = current
            current = {}
            continue
        if line[0].isspace() or ":" not in line:
            continue
        k, v = line.split(":", 1)
        current[k.strip()] = v.strip()
    if current.get("Package"):
        packages[current["Package"]] = current
    return packages


def resolve_dependencies(index: dict[str, dict[str, str]], roots: list[str]) -> list[str]:
    seen: set[str] = set()
    stack = list(roots)
    while stack:
        pkg = stack.pop()
        if pkg in seen or pkg not in index:
            continue
        seen.add(pkg)
        deps = index[pkg].get("Depends", "")
        for part in deps.split(","):
            name = re.split(r"[ (|]", part.strip())[0]
            if name and name not in seen and name in index:
                stack.append(name)
    return sorted(seen)


def unversion_so(name: str) -> str:
    m = VERSIONED_SO.match(name)
    return m.group(1) if m else name


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def download_verified(url: str, dest: Path, expected_sha256: str) -> None:
    req = urllib.request.Request(url, headers={"User-Agent": "VineOS-Fetcher/1.0"})
    with urllib.request.urlopen(req, timeout=120) as resp, dest.open("wb") as out:
        shutil.copyfileobj(resp, out)
    if expected_sha256:
        actual = sha256_file(dest)
        if actual.lower() != expected_sha256.lower():
            dest.unlink(missing_ok=True)
            raise ValueError(f"SHA-256 mismatch for {dest.name}: {actual} != {expected_sha256}")


def extract_deb(deb_path: Path, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run(["dpkg-deb", "-x", str(deb_path), str(out_dir)], check=True)


def patch_elf_dir(jni_dir: Path) -> int:
    patchelf = shutil.which("patchelf")
    if not patchelf:
        print("WARNING: patchelf not found; skipping ELF SONAME/RPATH patching")
        return 0

    staged = {p.name for p in jni_dir.glob("*.so")}
    patched = 0
    for elf in sorted(jni_dir.glob("*.so")):
        if elf.name in SYSTEM_LIBS:
            continue
        needed_proc = subprocess.run(
            [patchelf, "--print-needed", str(elf)],
            capture_output=True,
            text=True,
        )
        if needed_proc.returncode != 0:
            continue

        args = [patchelf]
        changed = False
        if elf.name not in BIN_RENAMES.values():
            soname_proc = subprocess.run(
                [patchelf, "--print-soname", str(elf)],
                capture_output=True,
                text=True,
            )
            soname = soname_proc.stdout.strip()
            if soname and soname != elf.name and unversion_so(soname) == elf.name:
                args.extend(["--set-soname", elf.name])
                changed = True

        for dep in needed_proc.stdout.splitlines():
            dep = dep.strip()
            if not dep or dep in SYSTEM_LIBS:
                continue
            target = unversion_so(dep)
            if dep != target and (target in staged or target in SYSTEM_LIBS):
                args.extend(["--replace-needed", dep, target])
                changed = True

        # Ensure Android linker64 finds bundled libs beside the executable.
        rpath_proc = subprocess.run(
            [patchelf, "--print-rpath", str(elf)],
            capture_output=True,
            text=True,
        )
        if rpath_proc.stdout.strip() != "$ORIGIN":
            args.extend(["--set-rpath", "$ORIGIN"])
            changed = True

        if changed:
            args.append(str(elf))
            res = subprocess.run(args, capture_output=True, text=True)
            if res.returncode == 0:
                patched += 1
    return patched


def trim_unused_libs(jni_dir: Path) -> int:
    """Keep only executables and their transitive DT_NEEDED closure inside jni_dir."""
    patchelf = shutil.which("patchelf")
    if not patchelf:
        return 0
    staged = {p.name: p for p in jni_dir.glob("*.so")}
    needed_map: dict[str, list[str]] = {}
    for name, path in staged.items():
        proc = subprocess.run([patchelf, "--print-needed", str(path)], capture_output=True, text=True)
        if proc.returncode == 0:
            needed_map[name] = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
    roots = [name for name in BIN_RENAMES.values() if name in staged]
    if not roots:
        return 0
    keep: set[str] = set()
    stack = list(roots)
    while stack:
        cur = stack.pop()
        if cur in keep:
            continue
        keep.add(cur)
        for dep in needed_map.get(cur, []):
            target = unversion_so(dep) if dep not in staged else dep
            if target in staged and target not in keep:
                stack.append(target)
    removed = 0
    for name, path in staged.items():
        if name not in keep:
            path.unlink(missing_ok=True)
            removed += 1
    return removed


def stage_files(extract_root: Path, jni_dir: Path, bios_dir: Path) -> dict[str, int]:
    jni_dir.mkdir(parents=True, exist_ok=True)
    bios_dir.mkdir(parents=True, exist_ok=True)
    counts = {"bins": 0, "libs": 0, "bios": 0, "patched": 0, "trimmed": 0}
    prefix = extract_root / "data" / "data" / "com.termux" / "files" / "usr"

    bin_dir = prefix / "bin"
    if bin_dir.is_dir():
        for src_name, dst_name in BIN_RENAMES.items():
            src = bin_dir / src_name
            if src.is_file():
                dst = jni_dir / dst_name
                shutil.copy2(src.resolve(), dst)
                dst.chmod(0o755)
                counts["bins"] += 1

    lib_dir = prefix / "lib"
    if lib_dir.is_dir():
        for item in sorted(lib_dir.iterdir()):
            if ".so" not in item.name or item.is_dir():
                continue
            target_name = unversion_so(item.name)
            if target_name in SYSTEM_LIBS or not target_name.endswith(".so"):
                continue
            # Prefer real files over broken/internal symlinks; skip Termux stub libc++ conflict checks? Keep libc++_shared.so.
            try:
                resolved = item.resolve(strict=True)
            except FileNotFoundError:
                continue
            if not resolved.is_file():
                continue
            dst = jni_dir / target_name
            if not dst.exists():
                shutil.copy2(resolved, dst)
                dst.chmod(0o755)
                counts["libs"] += 1

    qemu_share = prefix / "share" / "qemu"
    if qemu_share.is_dir():
        for item in qemu_share.iterdir():
            if item.is_file() and item.name in KEEP_BIOS:
                dst = bios_dir / item.name
                shutil.copy2(item, dst)
                dst.chmod(0o644)
                counts["bios"] += 1

    counts["patched"] = patch_elf_dir(jni_dir)
    counts["trimmed"] = trim_unused_libs(jni_dir)
    return counts


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mirror", default=DEFAULT_MIRROR)
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--include-x86-64", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()

    roots = list(ROOT_PACKAGES)
    if args.include_x86_64:
        roots.append("qemu-system-x86-64-headless")

    index_url = f"{args.mirror.rstrip('/')}/{INDEX_PATH}"
    print(f"Fetching Termux index: {index_url}")
    req = urllib.request.Request(index_url, headers={"User-Agent": "VineOS-Fetcher/1.0"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        index = parse_packages_index(resp.read().decode("utf-8", errors="replace"))

    wanted = resolve_dependencies(index, roots)
    total_bytes = sum(int(index[p].get("Size", 0)) for p in wanted)
    print(f"Resolved {len(wanted)} packages ({total_bytes / 1024 / 1024:.1f} MB total)")

    if args.dry_run:
        return 0

    jni_dir = args.repo_root / "app" / "src" / "main" / "jniLibs" / "arm64-v8a"
    bios_dir = args.repo_root / "app" / "src" / "main" / "assets" / "qemu"
    if jni_dir.exists():
        shutil.rmtree(jni_dir)
    with tempfile.TemporaryDirectory(prefix="vineos-rootless-") as td:
        tmp = Path(td)
        extract_root = tmp / "root"
        for i, name in enumerate(wanted, 1):
            meta = index[name]
            deb_url = f"{args.mirror.rstrip('/')}/{meta['Filename']}"
            deb_path = tmp / Path(meta["Filename"]).name
            print(f"[{i}/{len(wanted)}] {name}...")
            download_verified(deb_url, deb_path, meta.get("SHA256", ""))
            extract_deb(deb_path, extract_root)
        counts = stage_files(extract_root, jni_dir, bios_dir)
        print(f"Staged into {jni_dir} & {bios_dir}: {counts}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
