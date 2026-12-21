#!/usr/bin/env python3
"""Packs a VineOS ROM into a .vrom with a container profile, a hypervisor (hv) profile, or both."""

import argparse
import hashlib
import json
import re
import struct
import sys
import tempfile
import zipfile
from pathlib import Path

CONTAINER_PAYLOAD = ("ramdisk.img", "vendor.img", "system.img")
DEFAULT_DISKS = ("system.img", "vendor.img", "product.img")
ARCH = "aarch64"
ARCH_ALIASES = {"arm64": ARCH, "arm64-v8a": ARCH}
PROFILES = ("cuttlefish", "generic")
GPUS = ("auto", "none", "software", "gfxstream", "virgl")
DEFAULT_CMDLINE = {"cuttlefish": "console=hvc0 androidboot.hardware=cutf_cvm", "generic": "console=hvc0"}
DEFAULT_USERDATA = "userdata.img"
DEFAULT_MIN_HOST_API = 34
MAX_DISKS = 8
MAX_CMDLINE = 1536
MAX_USERDATA_MB = 2048
MIN_SIDE, MAX_SIDE, MIN_DPI, MAX_DPI = 240, 4096, 80, 800
ABIS = ("arm64-v8a", "armeabi-v7a", "armeabi", "x86_64", "x86")
ISAS = ("arm64", "arm", "x86_64", "x86")
ISA_OF = {"arm64-v8a": "arm64", "armeabi-v7a": "arm", "armeabi": "arm", "x86_64": "x86_64", "x86": "x86"}
MAX_ABIS, MAX_ISAS = 8, 4
DEFAULT_PROVIDER = "vinex"
PROVIDER = re.compile(r"[a-z0-9]{1,16}")
FILE_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]{0,63}")
DISPLAY = re.compile(r"(\d{1,5})x(\d{1,5})@(\d{1,4})")
SPARSE_MAGIC = 0xED26FF3A
CHUNK_RAW, CHUNK_FILL, CHUNK_DONT_CARE, CHUNK_CRC = 0xCAC1, 0xCAC2, 0xCAC3, 0xCAC4


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1 << 20):
            digest.update(chunk)
    return digest.hexdigest()


def is_safe_name(name) -> bool:
    return isinstance(name, str) and FILE_NAME.fullmatch(name) is not None and ".." not in name


def is_safe_cmdline(text) -> bool:
    return isinstance(text, str) and len(text) <= MAX_CMDLINE and all(0x20 <= ord(c) <= 0x7E for c in text)


def safe_name(name: str) -> str:
    if not is_safe_name(name):
        raise SystemExit(f"{name!r} is not a plain file name VineOS accepts")
    return name


def is_int(value) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def hv_problem(obj) -> "str | None":
    """Returns why an hv section would be refused by the app (engine/HvSpec.kt), or None when it is fine."""
    if not isinstance(obj, dict):
        return "the hv section is missing"
    arch = obj.get("arch")
    if not isinstance(arch, str) or ARCH_ALIASES.get(arch.lower(), arch.lower()) != ARCH:
        return "arch must be aarch64"
    kernel = obj.get("kernel")
    if not is_safe_name(kernel):
        return "kernel must be a plain file name"
    initrd = obj.get("initrd", "")
    if not isinstance(initrd, str) or (initrd and not is_safe_name(initrd)):
        return "initrd must be empty or a plain file name"
    if not is_safe_cmdline(obj.get("cmdline", "")):
        return f"cmdline must be printable ASCII and at most {MAX_CMDLINE} characters"
    bootconfig = obj.get("bootconfig", "")
    if not isinstance(bootconfig, str) or (bootconfig and not is_safe_name(bootconfig)):
        return "bootconfig must be empty or a plain file name"
    disks = obj.get("disks", [])
    if not isinstance(disks, list) or not 1 <= len(disks) <= MAX_DISKS:
        return f"an hv ROM takes between 1 and {MAX_DISKS} disks"
    files = []
    for entry in disks:
        if not isinstance(entry, dict) or not is_safe_name(entry.get("file")):
            return "every disk needs a plain file name"
        if not isinstance(entry.get("readOnly", True), bool):
            return "readOnly must be true or false"
        files.append(entry["file"])
    if len(set(files)) != len(files):
        return "the disks must be different files"
    userdata = obj.get("userdata", DEFAULT_USERDATA)
    if not is_safe_name(userdata) or userdata in files:
        return "userdata must be a plain file name that is not one of the disks"
    fixed = [name for name in (kernel, initrd, bootconfig) if name]
    if any(name == userdata or name in files for name in fixed) or len(set(fixed)) != len(fixed):
        return "kernel, initrd, bootconfig, userdata and the disks must all be different files"
    if obj.get("profile", "cuttlefish") not in PROFILES:
        return "profile must be cuttlefish or generic"
    if obj.get("gpu", "auto") not in GPUS:
        return "gpu must be auto, none, software, gfxstream or virgl"
    if "display" in obj:
        display = obj["display"]
        if not isinstance(display, dict) or not all(is_int(display.get(k)) for k in ("width", "height", "dpi")):
            return "display needs integer width, height and dpi"
        if not all(MIN_SIDE <= display[k] <= MAX_SIDE for k in ("width", "height")) or not MIN_DPI <= display["dpi"] <= MAX_DPI:
            return f"display sides must be {MIN_SIDE} to {MAX_SIDE} and dpi {MIN_DPI} to {MAX_DPI}"
    min_api = obj.get("minHostApi", DEFAULT_MIN_HOST_API)
    if not is_int(min_api) or not 21 <= min_api <= 99:
        return "minHostApi must be a number from 21 to 99"
    return None


def name_list_problem(value, known, limit: int, what: str) -> "str | None":
    if not isinstance(value, list) or not 1 <= len(value) <= limit:
        return f"{what} takes 1 to {limit} names"
    if any(not isinstance(v, str) or v not in known for v in value):
        return f"{what} may only name {', '.join(known)}"
    if len(set(value)) != len(value):
        return f"{what} must not repeat a name"
    return None


def abi_problem(obj, abis: list) -> "str | None":
    """Returns why an abi section would be refused by the app (data/models/AbiSpec.kt), or None when it is fine."""
    if not isinstance(obj, dict):
        return "the abi section is missing"
    if "native" in obj:
        problem = name_list_problem(obj["native"], ABIS, MAX_ABIS, "native")
        if problem:
            return problem
        if any(a not in abis for a in obj["native"]):
            return "every native ABI must also be in --abis"
    if "bridge" in obj:
        bridge = obj["bridge"]
        if not isinstance(bridge, dict):
            return "bridge must be an object with provider and isas"
        provider = bridge.get("provider")
        if not isinstance(provider, str) or PROVIDER.fullmatch(provider) is None:
            return "bridge provider must be 1 to 16 characters of a-z and 0-9"
        problem = name_list_problem(bridge.get("isas"), ISAS, MAX_ISAS, "bridge isas")
        if problem:
            return problem
    return None


def abi_section(args: argparse.Namespace) -> "dict | None":
    """The manifest abi section from --abi-native and --abi-bridge-isas, or None when neither is given."""
    if args.abi_native is None and args.abi_bridge_isas is None:
        if args.abi_bridge_provider is not None:
            raise SystemExit("--abi-bridge-provider needs --abi-bridge-isas")
        return None
    isas = args.abi_bridge_isas or []
    implied = [a for a in args.abis if ISA_OF.get(a) in isas]
    native = args.abi_native if args.abi_native is not None else [a for a in args.abis if a not in implied]
    if not native:
        raise SystemExit("every ABI in --abis is translated by the bridge, --abi-native must name the ABIs the ROM runs itself")
    section = {"native": native}
    if args.abi_bridge_isas is not None:
        section["bridge"] = {"provider": DEFAULT_PROVIDER if args.abi_bridge_provider is None else args.abi_bridge_provider, "isas": args.abi_bridge_isas}
    problem = abi_problem(section, args.abis)
    if problem:
        raise SystemExit(f"abi section refused: {problem}")
    stray = [a for a in args.abis if a not in native and a not in implied]
    if stray:
        raise SystemExit(f"--abis names {', '.join(stray)}, which is neither in --abi-native nor translated by the bridge")
    return section


def hv_files(section: dict) -> list:
    """Every payload file the hv section names, in the order the engine needs them."""
    names = [section["kernel"], section.get("initrd", ""), section.get("bootconfig", "")]
    names += [d["file"] for d in section["disks"]]
    return list(dict.fromkeys(n for n in names if n))


def parse_disk(spec: str) -> dict:
    name, _, mode = spec.partition(":")
    if mode not in ("", "ro", "rw"):
        raise SystemExit(f"disk mode must be ro or rw, got {mode!r}")
    return {"file": safe_name(name), "readOnly": mode != "rw"}


def parse_display(text: str) -> dict:
    m = DISPLAY.fullmatch(text)
    if not m:
        raise SystemExit("--hv-display must look like 1080x2400@420")
    return {"width": int(m[1]), "height": int(m[2]), "dpi": int(m[3])}


def hv_section(args: argparse.Namespace, src: Path) -> dict:
    initrd = args.hv_initrd if args.hv_initrd is not None else ("initrd.img" if (src / "initrd.img").is_file() else "")
    cmdline = args.hv_cmdline if args.hv_cmdline is not None else DEFAULT_CMDLINE[args.hv_profile]
    if args.hv_disk:
        specs = args.hv_disk
    elif (src / "super.img").is_file():
        specs = ["super.img"]
    else:
        specs = [n for n in DEFAULT_DISKS if (src / n).is_file()]
    section = {"arch": ARCH, "kernel": args.hv_kernel, "initrd": initrd, "cmdline": cmdline}
    if args.hv_bootconfig:
        section["bootconfig"] = args.hv_bootconfig
    section["disks"] = [parse_disk(spec) for spec in specs]
    section["userdata"] = args.hv_userdata
    section["profile"] = args.hv_profile
    if args.hv_display:
        section["display"] = parse_display(args.hv_display)
    section["gpu"] = args.hv_gpu
    section["minHostApi"] = args.hv_min_host_api
    problem = hv_problem(section)
    if problem:
        raise SystemExit(f"hv profile refused: {problem}")
    for name in hv_files(section):
        if not (src / name).is_file():
            raise SystemExit(f"{src / name} is missing")
    return section


def is_android_sparse(path: Path) -> bool:
    with path.open("rb") as f:
        head = f.read(4)
    return len(head) == 4 and struct.unpack("<I", head)[0] == SPARSE_MAGIC


def unsparse(src: Path, dst: Path) -> None:
    """Expands an Android sparse image into a raw file that keeps its holes."""
    with src.open("rb") as f, dst.open("wb") as out:
        head = f.read(28)
        if len(head) < 28:
            raise SystemExit(f"{src} is a cut off sparse image")
        magic, major, _, file_hdr, chunk_hdr, block, blocks, chunks, _ = struct.unpack("<I4H4I", head)
        if magic != SPARSE_MAGIC or major != 1 or file_hdr < 28 or chunk_hdr < 12 or not 512 <= block <= 1 << 20 or block % 4:
            raise SystemExit(f"{src} is not a sparse image this tool understands")
        f.seek(file_hdr)
        for _ in range(chunks):
            raw = f.read(chunk_hdr)
            if len(raw) < 12:
                raise SystemExit(f"{src} is a cut off sparse image")
            kind, _, size, total = struct.unpack("<2H2I", raw[:12])
            if kind == CHUNK_RAW:
                if total != chunk_hdr + size * block:
                    raise SystemExit(f"{src} has a damaged raw chunk")
                left = size * block
                while left:
                    piece = f.read(min(left, 1 << 20))
                    if not piece:
                        raise SystemExit(f"{src} is a cut off sparse image")
                    out.write(piece)
                    left -= len(piece)
            elif kind == CHUNK_FILL:
                fill = f.read(4)
                if len(fill) < 4:
                    raise SystemExit(f"{src} is a cut off sparse image")
                if fill == b"\0\0\0\0":
                    out.seek(size * block, 1)
                else:
                    for _ in range(size):
                        out.write(fill * (block // 4))
            elif kind == CHUNK_DONT_CARE:
                out.seek(size * block, 1)
            elif kind == CHUNK_CRC:
                f.read(4)
            else:
                raise SystemExit(f"{src} has an unknown sparse chunk type {kind:#x}")
        out.truncate(blocks * block)


def zero_sha256(size: int) -> str:
    digest, block = hashlib.sha256(), bytes(1 << 20)
    for _ in range(size >> 20):
        digest.update(block)
    return digest.hexdigest()


def write_zeros(zf: zipfile.ZipFile, name: str, size: int) -> None:
    info = zipfile.ZipInfo(name)
    info.compress_type = zipfile.ZIP_DEFLATED
    block = bytes(1 << 20)
    with zf.open(info, "w", force_zip64=True) as entry:
        for _ in range(size >> 20):
            entry.write(block)


def build(args: argparse.Namespace) -> Path:
    src, out = Path(args.images), Path(args.output)
    hv = bool(args.hv_kernel)
    if args.engines is None:
        both = hv and all((src / n).is_file() for n in ("ramdisk.img", "system.img"))
        engines = "both" if both else "hv" if hv else "container"
    else:
        engines = args.engines
    if engines in ("both", "hv") and not hv:
        raise SystemExit(f"--engines {engines} needs --hv-kernel")
    if engines == "container" and hv:
        raise SystemExit("--engines container does not take --hv-kernel")
    problem = name_list_problem(args.abis, ABIS, MAX_ABIS, "--abis")
    if problem:
        raise SystemExit(problem)
    abi = abi_section(args)
    if hv and "arm64-v8a" not in args.abis:
        raise SystemExit("an hv ROM is aarch64 only, --abis must include arm64-v8a")
    if not 0 <= args.hv_userdata_size <= MAX_USERDATA_MB:
        raise SystemExit(f"--hv-userdata-size must be 0 to {MAX_USERDATA_MB} MiB")

    names = []
    if engines != "hv":
        for name in ("ramdisk.img", "system.img"):
            if not (src / name).is_file():
                raise SystemExit(f"{src / name} is missing")
        names += [n for n in CONTAINER_PAYLOAD if (src / n).is_file()]
    section = hv_section(args, src) if hv else None
    seeded = 0
    if section:
        names += hv_files(section)
        userdata = section["userdata"]
        if (src / userdata).is_file():
            names.append(userdata)
        elif args.hv_userdata_size:
            seeded = args.hv_userdata_size << 20
    names = list(dict.fromkeys(names))

    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        files = {}
        for name in names:
            path = src / name
            if is_android_sparse(path):
                raw = Path(tmp) / name
                unsparse(path, raw)
                path = raw
            files[name] = path
        sha = {name: sha256_of(path) for name, path in files.items()}
        if seeded:
            sha[section["userdata"]] = zero_sha256(seeded)
        manifest = {
            "displayName": args.name,
            "androidVersion": args.android_version,
            "apiLevel": args.api_level,
            "description": args.description,
            "supportedAbis": args.abis,
            "sha256": sha,
        }
        if abi:
            manifest["abi"] = abi
        if section:
            manifest["hv"] = section
            manifest["engines"] = {"both": ["container", "hv"], "hv": ["hv"]}[engines]
        compression = zipfile.ZIP_DEFLATED if args.compress else zipfile.ZIP_STORED
        with zipfile.ZipFile(out, "w", compression, allowZip64=True) as zf:
            zf.writestr("manifest.json", json.dumps(manifest, indent=2) + "\n")
            for name, path in files.items():
                zf.write(path, name)
            if seeded:
                write_zeros(zf, section["userdata"], seeded)
    return out


def parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("images", help="folder holding the payload files (ramdisk.img and system.img for a container ROM)")
    p.add_argument("output", help="the .vrom file to write")
    p.add_argument("--name", required=True)
    p.add_argument("--android-version", required=True)
    p.add_argument("--api-level", required=True, type=int)
    p.add_argument("--abis", nargs="+", default=["arm64-v8a"])
    p.add_argument("--description", default="")
    abi = p.add_argument_group("ABI bridge (apps built for other ABIs)")
    abi.add_argument("--abi-native", nargs="+", metavar="ABI", help="ABIs the ROM runs without translation, default every --abis entry the bridge does not translate")
    abi.add_argument("--abi-bridge-isas", nargs="+", metavar="ISA", help="ISAs the ROM's bridge translates: arm64 arm x86_64 x86")
    abi.add_argument("--abi-bridge-provider", help=f"bridge provider name, default {DEFAULT_PROVIDER}")
    p.add_argument("--compress", action="store_true", help="deflate the files, worth it for a disk image that is mostly empty")
    p.add_argument("--engines", choices=("both", "container", "hv"), help="default both when a container payload is present, else hv")
    hv = p.add_argument_group("hypervisor profile (hardware accelerated virtual machine)")
    hv.add_argument("--hv-kernel", help="arm64 kernel Image inside the images folder, turns the profile on")
    hv.add_argument("--hv-initrd", help="ramdisk inside the images folder, empty for none, default initrd.img when present")
    hv.add_argument("--hv-bootconfig", help="bootconfig text file inside the images folder, the engine appends it to the initrd")
    hv.add_argument("--hv-cmdline", help="kernel command line, default console=hvc0 androidboot.hardware=cutf_cvm")
    hv.add_argument("--hv-disk", action="append", metavar="FILE[:ro|:rw]", help="disk in boot order, default super.img or system.img, vendor.img, product.img")
    hv.add_argument("--hv-userdata", default=DEFAULT_USERDATA, help="name of the writable userdata image")
    hv.add_argument("--hv-userdata-size", type=int, default=0, metavar="MIB", help="ships an empty userdata image of this size when the folder has none")
    hv.add_argument("--hv-profile", default="cuttlefish", choices=PROFILES)
    hv.add_argument("--hv-display", metavar="WxH@DPI", help="default guest screen, for example 1080x2400@420")
    hv.add_argument("--hv-gpu", default="auto", choices=GPUS)
    hv.add_argument("--hv-min-host-api", default=DEFAULT_MIN_HOST_API, type=int)
    return p


def main() -> None:
    out = build(parser().parse_args())
    print(f"Wrote {out} ({out.stat().st_size} bytes)", file=sys.stderr)


if __name__ == "__main__":
    main()
