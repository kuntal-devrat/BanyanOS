#!/usr/bin/env python3
"""Turns a Cuttlefish arm64 build output folder into a VineOS hv payload folder, a manifest.json and optionally a .vrom."""

import argparse
import gzip
import json
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import package_vrom  # noqa: E402

BOOT_MAGIC = b"ANDROID!"
VENDOR_MAGIC = b"VNDRBOOT"
BOOT_PAGE = 4096
BOOT_HEADER_SIZE = {3: 1580, 4: 1584}
VENDOR_HEADER_SIZE = {3: 2112, 4: 2128}
RAMDISK_RECOVERY = 2
BOOTCONFIG_MAGIC = b"#BOOTCONFIG\n"
BOOTCONFIG_FOOTER = 8 + len(BOOTCONFIG_MAGIC)
BOOTCONFIG_ALIGN = 4
BOOTCONFIG_MAX = 32 * 1024 - 8
LZ4_LEGACY, LZ4_FRAME = b"\x02\x21\x4c\x18", b"\x04\x22\x4d\x18"
ARM64_MAGIC_AT = (56, b"ARM\x64")
DEFAULT_DISKS = ("system.img", "system_ext.img", "vendor.img", "product.img", "odm.img", "vendor_dlkm.img", "system_dlkm.img")
EXTRA_DISKS = ("vendor_dlkm.img", "system_dlkm.img")
DEFAULT_BOOTCONFIG = {
    "androidboot.force_normal_boot": "1",
    "androidboot.verifiedbootstate": "orange",
    "androidboot.vbmeta.device_state": "unlocked",
}
TOKEN = re.compile(r'(?:[^\s"]+|"[^"]*")+')
KEY = re.compile(r"[A-Za-z0-9_.-]+")
KEY_IN_TEXT = re.compile(r"(?:^|[;\n])\s*([A-Za-z0-9_.-]+)\s*[:+]?=")


class ImageError(Exception):
    pass


def align(value: int, unit: int) -> int:
    return (value + unit - 1) // unit * unit


def cstring(raw: bytes) -> str:
    return raw.split(b"\0", 1)[0].decode("ascii", "replace")


def section(data: bytes, start: int, size: int, what: str) -> bytes:
    if size == 0:
        return b""
    if start + size > len(data):
        raise ImageError(f"the {what} runs past the end of the image")
    return data[start:start + size]


def parse_boot(data: bytes) -> dict:
    """Reads a boot image header v3 or v4: kernel, ramdisk, signature and command line."""
    if len(data) < BOOT_HEADER_SIZE[3] or data[:8] != BOOT_MAGIC:
        raise ImageError("not an Android boot image")
    kernel_size, ramdisk_size, _os, header_size = struct.unpack_from("<4I", data, 8)
    (version,) = struct.unpack_from("<I", data, 40)
    if version not in BOOT_HEADER_SIZE:
        raise ImageError(f"boot image header version {version} is not supported, only 3 and 4 are")
    if header_size < BOOT_HEADER_SIZE[version] or header_size > BOOT_PAGE:
        raise ImageError("the boot image header size is wrong")
    signature_size = struct.unpack_from("<I", data, 1580)[0] if version == 4 else 0
    kernel_at = BOOT_PAGE
    ramdisk_at = kernel_at + align(kernel_size, BOOT_PAGE)
    signature_at = ramdisk_at + align(ramdisk_size, BOOT_PAGE)
    return {
        "version": version,
        "kernel": section(data, kernel_at, kernel_size, "kernel"),
        "ramdisk": section(data, ramdisk_at, ramdisk_size, "ramdisk"),
        "signature": section(data, signature_at, signature_size, "signature"),
        "cmdline": cstring(data[44:44 + 1536]),
    }


def parse_vendor_boot(data: bytes) -> dict:
    """Reads a vendor boot header v3 or v4: vendor ramdisk fragments, DTB, command line and bootconfig."""
    if len(data) < VENDOR_HEADER_SIZE[3] or data[:8] != VENDOR_MAGIC:
        raise ImageError("not an Android vendor boot image")
    (version, page) = struct.unpack_from("<2I", data, 8)
    if version not in VENDOR_HEADER_SIZE:
        raise ImageError(f"vendor boot header version {version} is not supported, only 3 and 4 are")
    if page < 512 or page > 1 << 20 or page & (page - 1):
        raise ImageError("the vendor boot page size is wrong")
    (ramdisk_size,) = struct.unpack_from("<I", data, 24)
    header_size, dtb_size = struct.unpack_from("<2I", data, 2096)
    if header_size < VENDOR_HEADER_SIZE[version] or header_size > 4 * page:
        raise ImageError("the vendor boot header size is wrong")
    table_size = entries = entry_size = bootconfig_size = 0
    if version == 4:
        table_size, entries, entry_size, bootconfig_size = struct.unpack_from("<4I", data, 2112)
    ramdisk_at = align(header_size, page)
    dtb_at = ramdisk_at + align(ramdisk_size, page)
    table_at = dtb_at + align(dtb_size, page)
    bootconfig_at = table_at + align(table_size, page)
    ramdisk = section(data, ramdisk_at, ramdisk_size, "vendor ramdisk")
    fragments = []
    if entries:
        if entry_size < 44 or entries * entry_size > table_size:
            raise ImageError("the vendor ramdisk table is damaged")
        table = section(data, table_at, table_size, "vendor ramdisk table")
        for i in range(entries):
            size, offset, kind = struct.unpack_from("<3I", table, i * entry_size)
            if offset + size > len(ramdisk):
                raise ImageError("a vendor ramdisk fragment runs past the ramdisk section")
            fragments.append({"type": kind, "name": cstring(table[i * entry_size + 12:i * entry_size + 44]), "data": ramdisk[offset:offset + size]})
    return {
        "version": version,
        "ramdisk": ramdisk,
        "fragments": fragments,
        "cmdline": cstring(data[28:28 + 2048]),
        "bootconfig": section(data, bootconfig_at, bootconfig_size, "bootconfig"),
    }


def vendor_ramdisk(vendor: dict) -> bytes:
    """The vendor ramdisk for a normal boot: every fragment but the recovery ones, or the whole section for v3."""
    if not vendor["fragments"]:
        return vendor["ramdisk"]
    return b"".join(pad4(f["data"]) for f in vendor["fragments"] if f["type"] != RAMDISK_RECOVERY)


def pad4(blob: bytes) -> bytes:
    return blob + bytes(-len(blob) % 4)


def lz4_block(src: bytes, out: bytearray) -> None:
    i, n = 0, len(src)
    try:
        while i < n:
            token = src[i]
            i += 1
            length = token >> 4
            if length == 15:
                while True:
                    extra = src[i]
                    i += 1
                    length += extra
                    if extra != 255:
                        break
            out += src[i:i + length]
            i += length
            if i >= n:
                return
            offset = src[i] | src[i + 1] << 8
            i += 2
            match = token & 15
            if match == 15:
                while True:
                    extra = src[i]
                    i += 1
                    match += extra
                    if extra != 255:
                        break
            match += 4
            if offset == 0 or offset > len(out):
                raise ImageError("the LZ4 kernel is damaged")
            start = len(out) - offset
            if offset >= match:
                out += out[start:start + match]
            else:
                for k in range(match):
                    out.append(out[start + k])
    except IndexError:
        raise ImageError("the LZ4 kernel is cut off") from None


def lz4_decompress(blob: bytes) -> bytes:
    out, i = bytearray(), 0
    if blob[:4] == LZ4_LEGACY:
        i = 4
        while i + 4 <= len(blob):
            if blob[i:i + 4] in (LZ4_LEGACY, LZ4_FRAME):
                i += 4
                continue
            (size,) = struct.unpack_from("<I", blob, i)
            lz4_block(blob[i + 4:i + 4 + size], out)
            i += 4 + size
        return bytes(out)
    flags = blob[4]
    i = 6 + (8 if flags & 8 else 0) + (4 if flags & 1 else 0) + 1
    while True:
        (word,) = struct.unpack_from("<I", blob, i)
        i += 4
        if word == 0:
            return bytes(out)
        size = word & 0x7FFFFFFF
        if size > len(blob) - i:
            raise ImageError("the LZ4 kernel is cut off")
        if word & 0x80000000:
            out += blob[i:i + size]
        else:
            lz4_block(blob[i:i + size], out)
        i += size + (4 if flags & 16 else 0)


def kernel_image(blob: bytes, allow_unknown: bool = False) -> bytes:
    """Returns an uncompressed arm64 kernel, unpacking gzip and LZ4 and refusing anything that is not arm64."""
    try:
        if blob[:2] == b"\x1f\x8b":
            blob = gzip.decompress(blob)
        elif blob[:4] in (LZ4_LEGACY, LZ4_FRAME):
            blob = lz4_decompress(blob)
    except (OSError, EOFError, IndexError, struct.error) as e:
        raise ImageError(f"the compressed kernel is damaged ({e})") from None
    at, magic = ARM64_MAGIC_AT
    if blob[at:at + 4] == magic:
        return blob
    if blob[:4] == b"\x7fELF" and struct.unpack_from("<H", blob, 18)[0] == 183:
        return blob
    if blob[:2] == b"MZ" or blob[0x202:0x206] == b"HdrS":
        raise ImageError("the kernel is for x86, VineOS has no CPU emulation so it needs an arm64 kernel")
    if not allow_unknown:
        raise ImageError("the kernel is not an arm64 Image (use --allow-unknown-kernel to pack it anyway)")
    return blob


def checksum(data: bytes) -> int:
    return sum(data) & 0xFFFFFFFF


def bootconfig_valid(text: str) -> bool:
    return bool(text) and len(text) <= BOOTCONFIG_MAX and all(0x20 <= ord(c) <= 0x7E or c in "\n\t" for c in text)


def build_trailer(text: str, offset: int = 0) -> bytes:
    """The Android bootconfig trailer: text, NUL, zero padding, then size, checksum (both LE32) and the magic."""
    data = text.encode("ascii") + b"\0"
    total = offset + len(data) + BOOTCONFIG_FOOTER
    padded = data + bytes(-total % BOOTCONFIG_ALIGN)
    return padded + struct.pack("<II", len(padded), checksum(data)) + BOOTCONFIG_MAGIC


def split_trailer(blob: bytes) -> tuple:
    """Returns (data without the trailer, bootconfig text or None), checking size and checksum."""
    if len(blob) < BOOTCONFIG_FOOTER or not blob.endswith(BOOTCONFIG_MAGIC):
        return blob, None
    size, csum = struct.unpack_from("<II", blob, len(blob) - BOOTCONFIG_FOOTER)
    end = len(blob) - BOOTCONFIG_FOOTER
    if size > end or size > BOOTCONFIG_MAX + 8:
        raise ImageError("the bootconfig trailer has a wrong size")
    data = blob[end - size:end]
    if checksum(data) != csum:
        raise ImageError("the bootconfig trailer has a wrong checksum")
    return blob[:end - size], data.rstrip(b"\0").decode("ascii", "replace")


def bootconfig_text(blob: bytes, what: str) -> str:
    _, text = split_trailer(blob)
    if text is None:
        text = blob.rstrip(b"\0").decode("ascii", "replace")
    text = text.replace("\r\n", "\n").replace("\0", "")
    if text and not text.endswith("\n"):
        text += "\n"
    if text and not bootconfig_valid(text):
        raise ImageError(f"the {what} is not plain ASCII bootconfig text of at most {BOOTCONFIG_MAX} characters")
    return text


def format_pair(pair: str) -> str:
    key, _, value = pair.partition("=")
    if "=" not in pair or not KEY.fullmatch(key) or not all(0x20 <= ord(c) <= 0x7E and c not in '"\\' for c in value):
        raise SystemExit(f"--bootconfig-add needs KEY=VALUE with a plain key and no quotes in the value, got {pair!r}")
    return f'{key} = "{value}"\n'


def assemble_bootconfig(parts: list, extra: list, defaults: bool) -> str:
    text = "".join(parts)
    for pair in extra:
        text += format_pair(pair)
    if defaults:
        present = set(KEY_IN_TEXT.findall(text))
        for key, value in DEFAULT_BOOTCONFIG.items():
            if key not in present:
                text += f'{key} = "{value}"\n'
    if text and not bootconfig_valid(text):
        raise ImageError(f"the bootconfig is longer than {BOOTCONFIG_MAX} characters or not plain ASCII")
    return text


def assemble_cmdline(vendor: str, boot: str, extra: str, console: str, hardware: str, bootconfig: bool) -> str:
    tokens = [t for part in (vendor, boot, extra) for t in TOKEN.findall(part) if not t.startswith("console=")]
    tokens = list(dict.fromkeys(tokens))
    if not any(t.startswith("androidboot.hardware=") for t in tokens):
        tokens.append(f"androidboot.hardware={hardware}")
    if bootconfig and "bootconfig" not in tokens:
        tokens.append("bootconfig")
    text = " ".join([f"console={console}", *tokens])
    if not package_vrom.is_safe_cmdline(text):
        raise ImageError(f"the kernel command line is not printable ASCII or is longer than {package_vrom.MAX_CMDLINE} characters")
    return text


def copy_sparse(src: Path, dst: Path) -> None:
    """Copies a raw image and leaves holes where the source is all zeros."""
    zero = bytes(1 << 20)
    with src.open("rb") as f, dst.open("wb") as out:
        while chunk := f.read(1 << 20):
            if chunk == zero[:len(chunk)]:
                out.seek(len(chunk), 1)
            else:
                out.write(chunk)
        out.truncate(src.stat().st_size)


def copy_image(src: Path, dst: Path) -> None:
    if package_vrom.is_android_sparse(src):
        package_vrom.unsparse(src, dst)
    else:
        copy_sparse(src, dst)


def read_optional(path: Path) -> "bytes | None":
    return path.read_bytes() if path.is_file() else None


def pick_disks(cf: Path, requested: list) -> list:
    if requested:
        return requested
    if (cf / "super.img").is_file():
        return ["super.img", *[n for n in EXTRA_DISKS if (cf / n).is_file()]]
    return [n for n in DEFAULT_DISKS if (cf / n).is_file()]


def import_cuttlefish(args: argparse.Namespace) -> dict:
    cf, out = Path(args.cuttlefish_dir), Path(args.out_dir)
    if not (cf / "boot.img").is_file():
        raise ImageError(f"{cf / 'boot.img'} is missing, is this a Cuttlefish build output folder?")
    if out.resolve() == cf.resolve():
        raise ImageError("the output folder must be a different folder")
    boot = parse_boot((cf / "boot.img").read_bytes())
    init_boot_data = read_optional(cf / "init_boot.img")
    init_boot = parse_boot(init_boot_data) if init_boot_data else None
    vendor_data = read_optional(cf / "vendor_boot.img")
    vendor = parse_vendor_boot(vendor_data) if vendor_data else None
    if vendor is None:
        print("warning: vendor_boot.img is missing, the guest gets no vendor ramdisk", file=sys.stderr)

    kernel = kernel_image(boot["kernel"], args.allow_unknown_kernel)
    generic = (init_boot or boot)["ramdisk"]
    ramdisk = pad4(vendor_ramdisk(vendor) if vendor else b"") + pad4(generic)
    if not ramdisk.strip(b"\0"):
        raise ImageError("no ramdisk found in init_boot.img, boot.img or vendor_boot.img")

    parts = []
    if vendor and vendor["bootconfig"]:
        parts.append(bootconfig_text(vendor["bootconfig"], "vendor_boot bootconfig"))
    for name in ("vendor-bootconfig", "bootconfig"):
        blob = read_optional(cf / name)
        if blob is not None:
            parts.append(bootconfig_text(blob, name))
    text = assemble_bootconfig(parts, args.bootconfig_add, not args.no_defaults)
    cmdline = assemble_cmdline(vendor["cmdline"] if vendor else "", boot["cmdline"], args.cmdline_add, args.console, args.hardware, bool(text))

    disks = pick_disks(cf, args.disk)
    if not disks:
        raise ImageError("no super.img, system.img or other system disk found")
    names = [package_vrom.parse_disk(spec)["file"] for spec in disks]
    for name in names:
        if not (cf / name).is_file():
            raise ImageError(f"{cf / name} is missing")

    out.mkdir(parents=True, exist_ok=True)
    (out / "kernel").write_bytes(kernel)
    initrd = ramdisk + build_trailer(text, len(ramdisk)) if args.embed_bootconfig and text else ramdisk
    (out / "initrd.img").write_bytes(initrd)
    if text and not args.embed_bootconfig:
        (out / "bootconfig").write_text(text, encoding="ascii")
    for name in names:
        copy_image(cf / name, out / name)
    userdata = cf / "userdata.img"
    if userdata.is_file() and not args.no_userdata:
        copy_image(userdata, out / "userdata.img")

    argv = [str(out), str(args.vrom or out / "unused.vrom"), "--name", args.name, "--android-version", args.android_version]
    argv += ["--api-level", str(args.api_level), "--description", args.description, "--engines", "hv", "--hv-kernel", "kernel"]
    argv += ["--hv-initrd", "initrd.img", f"--hv-cmdline={cmdline}", "--hv-gpu", args.gpu, "--hv-min-host-api", str(args.min_host_api)]
    argv += ["--hv-profile", "cuttlefish"]
    if text and not args.embed_bootconfig:
        argv += ["--hv-bootconfig", "bootconfig"]
    if args.display:
        argv += ["--hv-display", args.display]
    for spec in disks:
        argv += ["--hv-disk", spec]
    if args.compress:
        argv.append("--compress")
    packed = package_vrom.parser().parse_args(argv)
    manifest = {
        "displayName": packed.name,
        "androidVersion": packed.android_version,
        "apiLevel": packed.api_level,
        "description": packed.description,
        "supportedAbis": packed.abis,
        "hv": package_vrom.hv_section(packed, out),
        "engines": ["hv"],
    }
    files = package_vrom.hv_files(manifest["hv"]) + ([manifest["hv"]["userdata"]] if (out / manifest["hv"]["userdata"]).is_file() else [])
    manifest["sha256"] = {name: package_vrom.sha256_of(out / name) for name in files}
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    if args.vrom:
        package_vrom.build(packed)
    return manifest


def parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("cuttlefish_dir", help="Cuttlefish build output with boot.img, init_boot.img, vendor_boot.img, super.img or system.img")
    p.add_argument("out_dir", help="folder to write the payload files and manifest.json into")
    p.add_argument("--name", required=True)
    p.add_argument("--android-version", required=True)
    p.add_argument("--api-level", required=True, type=int)
    p.add_argument("--description", default="")
    p.add_argument("--vrom", help="also pack the folder into this .vrom file")
    p.add_argument("--compress", action="store_true", help="deflate the files in the .vrom")
    p.add_argument("--display", metavar="WxH@DPI", help="default guest screen, for example 1080x2400@420")
    p.add_argument("--gpu", default="auto", choices=package_vrom.GPUS)
    p.add_argument("--min-host-api", default=package_vrom.DEFAULT_MIN_HOST_API, type=int)
    p.add_argument("--disk", action="append", default=[], metavar="FILE[:ro|:rw]", help="disk in boot order, default super.img or the system images")
    p.add_argument("--no-userdata", action="store_true", help="do not ship userdata.img, the app creates an empty one")
    p.add_argument("--hardware", default="cutf_cvm", help="androidboot.hardware when the boot images do not set it")
    p.add_argument("--console", default="hvc0", help="kernel console, replaces any console= of the boot images")
    p.add_argument("--cmdline-add", default="", metavar="TEXT", help="extra kernel command line words")
    p.add_argument("--bootconfig-add", action="append", default=[], metavar="KEY=VALUE", help="extra bootconfig entry")
    p.add_argument("--no-defaults", action="store_true", help="skip the default androidboot.* bootconfig entries")
    p.add_argument("--embed-bootconfig", action="store_true", help="put the bootconfig trailer into initrd.img instead of a bootconfig file")
    p.add_argument("--allow-unknown-kernel", action="store_true", help="pack a kernel that is not recognisably arm64")
    return p


def main() -> None:
    try:
        manifest = import_cuttlefish(parser().parse_args())
    except ImageError as e:
        raise SystemExit(f"error: {e}") from None
    print(f"Imported {len(manifest['sha256'])} files, hv cmdline: {manifest['hv']['cmdline']}", file=sys.stderr)


if __name__ == "__main__":
    main()
