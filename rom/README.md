# VineOS ROM kit

Everything needed to make a ROM that VineOS can run, kept next to the engine that expects it.

**Status: written against the engine contracts and unit tested on a host with synthetic boot images. Nothing here has booted a real Android system, on a phone or anywhere else.** Treat the first boot of any ROM as the open milestone, not a given. Statements marked "expected" are knowledge from AOSP documentation, not measurements.

## What a VineOS ROM is

A ROM is a `.vrom` file: a zip with a `manifest.json` and the payload files it names, stored flat (no folders). The manifest says which engines can run it:

| Profile | Engine | What the ROM provides | Needs |
|---|---|---|---|
| `hv` | Vine Engine, hypervisor backends AVF or crosvm | A kernel, an initrd, one or more disk images and a command line. The ROM boots as a hardware accelerated virtual machine with its own kernel, init and SELinux. | An arm64 phone. AVF needs a one time `pm grant` through ADB or Shizuku, crosvm needs root. |
| container | Container engine | `ramdisk.img`, `system.img` and an optional `vendor.img`. The ROM's init runs as PID 1 on the phone's own kernel. | Root or Shizuku with root, and a patched init. |

`engines` in the manifest lists `container`, `hv` or both. A ROM with an `hv` section defaults to `["hv"]`, or `["container","hv"]` when it also carries the container payload.

There is no CPU emulation in VineOS 0.3.0. The guest runs on the phone's own CPU, so only guests built for the phone's architecture can run.

## Main path: a Cuttlefish arm64 image

The `hv` profile is built around the Android Cuttlefish phone target `aosp_cf_arm64_only_phone`, which already is a complete Android for a generic virtual machine (a GKI kernel, virtio devices, vsock).

1. Get the build output. Either build `aosp_cf_arm64_only_phone` (`lunch aosp_cf_arm64_only_phone-trunk_staging-userdebug` then `m`), or download the `aosp_cf_arm64_only_phone` build artifacts from ci.android.com and unzip `aosp_cf_arm64_only_phone-img-*.zip`. Use a userdebug build, SELinux permissive and `adb root` help a lot on a first boot.
2. Add the VineOS guest pieces to the image: `vinelinkd`, `init.vine.rc`, the agent and the helper scripts. See [`INIT_PATCH.md`](INIT_PATCH.md). Without `vinelinkd` the VM boots but the phone shows no screen.
3. Run the importer on the output folder:

```
python3 rom/cuttlefish/import_cuttlefish.py ~/cf/out ~/vine/cuttlefish-15 --name "Cuttlefish Android 15" --android-version 15 --api-level 35 --display 1080x2400@420 --vrom ~/vine/cuttlefish-15.vrom --compress
```

4. Import `cuttlefish-15.vrom` in the app, create an instance and start it. Open Show diagnostics on the instance screen to read the kernel console and the plan the app chose.

### What the importer does

| Step | Detail |
|---|---|
| Reads | `boot.img`, `init_boot.img` (optional), `vendor_boot.img` (optional but normal), `super.img` or `system.img`, `vendor.img`, `product.img` and friends, `userdata.img` when present, and `bootconfig` or `vendor-bootconfig` text files when present. |
| Boot images | Header versions 3 and 4 (Android 12 and newer). Version 4 vendor ramdisk tables are read, recovery fragments are skipped. Older headers are refused with a message. |
| Kernel | Taken from `boot.img`. gzip and LZ4 kernels are unpacked, so the payload is an uncompressed arm64 `Image`. An x86 kernel or anything not recognisably arm64 is refused (`--allow-unknown-kernel` overrides the second case). |
| Initrd | Vendor ramdisk first, then the generic ramdisk (`init_boot.img`, or `boot.img` on header version 3 builds without `init_boot`), the order the Android boot protocol uses. Fragments are padded to 4 bytes with zeros. |
| Bootconfig | The text from `vendor_boot` (version 4), then the `vendor-bootconfig` and `bootconfig` files, then `--bootconfig-add KEY=VALUE`, then a few defaults (`androidboot.force_normal_boot`, `androidboot.verifiedbootstate`, `androidboot.vbmeta.device_state`) unless the text already sets them or `--no-defaults` is given. Written as the plain text file `bootconfig`, and the engine appends the trailer to the initrd at start. With `--embed-bootconfig` the importer appends the trailer to `initrd.img` itself and the manifest has no `bootconfig`. |
| Command line | Vendor line, then boot line, then `--cmdline-add`. `console=` words are replaced by `console=hvc0`, duplicates are dropped, `androidboot.hardware=cutf_cvm` is added when missing (`--hardware` changes it) and the word `bootconfig` is added when there is a bootconfig, because the kernel ignores a bootconfig trailer without it. |
| Disks | `super.img` (plus `vendor_dlkm.img` and `system_dlkm.img` when they sit next to it), otherwise `system.img`, `system_ext.img`, `vendor.img`, `product.img`, `odm.img` and the dlkm images that exist. `--disk FILE[:ro\|:rw]` replaces the guess. Android sparse images are expanded to raw, raw images keep their holes. |
| Userdata | `userdata.img` is copied when present, `--no-userdata` skips it. The app creates an empty sparse one when the ROM has none. |
| Output | `kernel`, `initrd.img`, `bootconfig`, the disks, `userdata.img` and `manifest.json` in the output folder, and the `.vrom` when `--vrom` is given. The manifest passes the same checks as the app (`package_vrom.hv_problem`). |

The importer's defaults are the best known values for Cuttlefish and are not verified on a running guest. Every one has an option.

## Packing by hand: package_vrom.py

```
python3 rom/package_vrom.py ~/vine/cuttlefish-15 ~/vine/cuttlefish-15.vrom --name "Cuttlefish Android 15" --android-version 15 --api-level 35 --hv-kernel kernel --hv-bootconfig bootconfig --hv-disk super.img:ro --hv-display 1080x2400@420 --compress
```

A container ROM needs only the three images:

```
python3 rom/package_vrom.py images ~/vine/MyROM.vrom --name "My ROM" --android-version 13 --api-level 33
```

| Option | Meaning |
|---|---|
| `--name`, `--android-version`, `--api-level`, `--description`, `--abis` | Manifest fields. `--abis` defaults to `arm64-v8a` and must contain it for an `hv` ROM. |
| `--engines both\|container\|hv` | Default `both` when `--hv-kernel` is given and the folder has `ramdisk.img` and `system.img`, `hv` with only `--hv-kernel`, container without it. |
| `--hv-kernel FILE` | arm64 kernel inside the images folder. Turns the `hv` profile on. |
| `--hv-initrd FILE` | Ramdisk. Default `initrd.img` when present, empty for none. |
| `--hv-bootconfig FILE` | Bootconfig text file, the engine appends the trailer. |
| `--hv-cmdline TEXT` | Kernel command line. Default `console=hvc0 androidboot.hardware=cutf_cvm` (`console=hvc0` for the generic profile). |
| `--hv-disk FILE[:ro\|:rw]` | Disk in boot order, repeat up to 8 times. Default `super.img` if present, else `system.img`, `vendor.img` and `product.img` that exist. Read only unless `:rw`. |
| `--hv-userdata NAME` | Name of the writable userdata image, default `userdata.img`. |
| `--hv-userdata-size MIB` | Ships an empty userdata image of this size (0 to 2048) when the folder has none. Normally leave it out, the app creates a sparse one at the instance's storage size. |
| `--hv-profile cuttlefish\|generic` | `generic` is for an arm64 Android that is not a Cuttlefish build. |
| `--hv-display WxH@DPI` | Default guest screen, for example `1080x2400@420`. |
| `--hv-gpu auto\|none\|software\|gfxstream\|virgl` | Default graphics mode. |
| `--hv-min-host-api N` | Lowest Android SDK level of the phone, default 34. |
| `--compress` | Deflates the files. The default stores them, which is fast but makes the `.vrom` as large as its images. Use it for disk images that are mostly empty. |

The packager refuses everything the app would refuse (names, command line, disk count, display range, duplicate files), records the `sha256` of every payload file, expands Android sparse images to raw and keeps the zip free of unrelated files.

## What the guest needs

Details and build steps are in [`INIT_PATCH.md`](INIT_PATCH.md).

| Piece | Source | Needed for |
|---|---|---|
| `vinelinkd` at `/system/bin/vinelinkd` | `vinelink/` | Required. Streams the screen (vsock 5800), bridges the agent socket (5801) and streams logcat (5802). Uses the vinefb file when the HWC writer exists, else `screencap`. |
| `init.vine.rc` in `/system/etc/init/` | `init/` | Required. Starts `vinelinkd` and `vine-zram`, and creates `/vine`. |
| `vine-agent.jar` and its service | `agent/` | Input, app list, launching and icons. The agent now listens only on `/vine/agent.sock`. |
| `zram.sh`, `net.sh`, `gpu.sh` in `/system/etc/vine/` | `system/etc/vine/` | Optional. zram swap from `ro.boot.vine.zram`, network repair from `ro.boot.vine.net_if`, `net_prefix` and friends, renderer choice from `ro.boot.vine.gpu`. |
| HWC writer | `hwc/vinefb_writer.h` | Optional. `vinefb::Writer::create(width, height, format)` writes `/vine/vinefb`, which is cheaper and exact compared with screencap. |
| Kernel features | the ROM's kernel | virtio-blk, virtio console (`hvc0`), virtio-vsock, initramfs decompression for the ramdisk's format, optionally zram. Cuttlefish GKI kernels have them. |

The engine passes `androidboot.vine.display=<w>x<h>@<dpi>`, `androidboot.vine.zram=<mb>`, `androidboot.vine.gpu`, `androidboot.vine.perf` and `androidboot.vine.fps_cap` on the kernel command line. Android turns the `androidboot.*` words into `ro.boot.*` properties.

## The hv manifest section

```json
{
  "displayName": "Cuttlefish Android 15",
  "androidVersion": "15",
  "apiLevel": 35,
  "description": "AOSP aosp_cf_arm64_only_phone with the VineOS guest pieces",
  "supportedAbis": ["arm64-v8a"],
  "engines": ["hv"],
  "sha256": {
    "kernel": "d89bb74d0959778c779077d9b283ee431dd0bb31aebe71e8e8295a18ce5da761",
    "initrd.img": "96210fc03b02cc50c15a21ae133c65c876a90e3a115dbff1b29f48eb4a939acc",
    "bootconfig": "19d2801e9a3a1ca31a6127c8092f849a9a718ec373d2445a47736163b4cae33a",
    "super.img": "486452d504442877d576089b532ce5417d076e61b9f422611b68f962fc08d824",
    "vendor_dlkm.img": "8fe7fd1589b72c0bc0e595e3ddaf7c45445a7e5ffd38dec1a22d3db10007d4d1",
    "userdata.img": "cb4bb89ccf7263d481ad8b8d9067be682a15b5a5dd43aa560c2d2019ac197614"
  },
  "hv": {
    "arch": "aarch64",
    "kernel": "kernel",
    "initrd": "initrd.img",
    "cmdline": "console=hvc0 androidboot.hardware=cutf_cvm bootconfig",
    "bootconfig": "bootconfig",
    "disks": [
      {"file": "super.img", "readOnly": true},
      {"file": "vendor_dlkm.img", "readOnly": true}
    ],
    "userdata": "userdata.img",
    "profile": "cuttlefish",
    "display": {"width": 1080, "height": 2400, "dpi": 420},
    "gpu": "auto",
    "minHostApi": 34
  }
}
```

The hashes above are examples. The app validates this section strictly because a manifest is untrusted input and several fields end up on a command line.

| Field | Required | Meaning and rules |
|---|---|---|
| `arch` | yes | `aarch64` only (`arm64` and `arm64-v8a` are accepted as spellings). |
| `kernel` | yes | File name of the arm64 kernel, an uncompressed `Image` or an `Image.gz`. |
| `initrd` | no | File name of the ramdisk, empty or missing for none. A `bootconfig` needs an initrd to live in. |
| `cmdline` | no | Kernel command line: printable ASCII, at most 1536 characters. The engine adds the Vine parameters and the user's extra arguments, and refuses a start when the whole line passes 2000 characters, so keep this short. |
| `bootconfig` | no | File name of a bootconfig text file (printable ASCII, tabs and newlines, at most 64 KiB, the importer keeps it under 32 KiB). The engine appends it to the initrd in Android bootconfig format: the text, a NUL, zero padding to 4 bytes, then size and checksum as little endian 32 bit values and the magic `#BOOTCONFIG` plus a newline. The kernel only reads it when `bootconfig` is on the command line. An initrd that already ends in a trailer is left as it is. |
| `disks` | yes | One to 8 disks in boot order, each `{"file": NAME, "readOnly": BOOL}`, `readOnly` defaulting to true. They show up as `vda`, `vdb` and so on. Names must be different. Raw or sparse raw images only, not Android sparse images. |
| `userdata` | no | Name of the writable disk, default `userdata.img`. It is attached after the listed disks, is never listed in `disks`, and is created sparse by the app when the ROM does not ship it. |
| `profile` | no | `cuttlefish` (default) or `generic`. |
| `display` | no | Default screen `{"width","height","dpi"}`, sides 240 to 4096, dpi 80 to 800. The user can override it per instance. |
| `gpu` | no | `auto` (default), `none`, `software`, `gfxstream` or `virgl`. A default the user can override. `gfxstream` and `virgl` need a hypervisor build that offers them, which phones usually do not, so expect `auto` or `software` to be the useful values. |
| `minHostApi` | no | Lowest Android SDK level of the phone, 21 to 99, default 34. |

All file names match `^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$`, contain no `..`, and live directly in the instance folder. `kernel`, `initrd`, `bootconfig`, `userdata` and every disk must be different files.

## Size and RAM guidance

These are planning values, not measurements. Check your own build.

| Item | Guidance |
|---|---|
| `.vrom` size | As large as the raw disk images unless `--compress` is used. A Cuttlefish phone `super.img` is expected to be a few GB, and much of it compresses. Leave `userdata.img` out when you can. |
| Phone storage | The `.vrom`, plus the extracted instance (the disks again), plus the userdata image, which is sparse but may grow up to the instance's storage setting. Plan for about three times the `.vrom`, plus userdata. |
| Guest RAM | Expected minimum 3 GB for a Cuttlefish Android 14 or newer, 4 GB for comfortable use. The guest's RAM is taken from the phone while it runs, so a phone with 8 GB or more is the sensible floor. |
| zram | Expected benefit at 25 to 50 percent of guest RAM. `zram.sh` caps it at the guest's RAM and does nothing when the kernel has no zram. |
| vCPUs | Two to four. More cores than the guest can use only adds scheduling cost. |
| Display | `1080x2400@420` is the importer's usual choice. A smaller screen such as `720x1600@320` saves memory and CPU in `vinelinkd`. |

## What runs where

| Guest | AVF (no root after the one time grant) | crosvm (root) | Container (root) |
|---|---|---|---|
| Cuttlefish `aosp_cf_arm64_only_phone`, Android 13 to 16 | Expected to work in principle, untested | Expected to work in principle, untested | No |
| Other arm64 Android with virtio-blk, vsock and a virtio console (`generic` profile) | Possible in principle, untested | Possible in principle, untested | No |
| AOSP arm64 with the patched init and a `vinefb` writer | No | No | Yes, never booted |
| x86 and x86_64 Android (Android-x86, emulator x86 images) | Not supported | Not supported | Not supported unless the phone itself is x86 |
| 32 bit ARM only ROMs | Not supported, `hv` is aarch64 only | Not supported | Only when the phone can run 32 bit code natively |
| Google Android Emulator images (goldfish, ranchu) | No | No | No |

Nothing in this table has been tested on a real phone. The phone needs a usable hypervisor node (`/dev/kvm`, `/dev/gzvm` or `/dev/gunyah`) for crosvm, or the Android Virtualization Framework with its two permissions for AVF. The app's capability report shows which of these it found and why a start is not possible.

## Troubleshooting

| Symptom | What to check |
|---|---|
| The importer says the boot image header version is not supported | Only header versions 3 and 4 (Android 12 and newer builds) are read. Use a newer build. |
| The importer or packager refuses the kernel | An x86 kernel was packed, or the file is not an arm64 `Image`. Use the `Image` from an arm64 build. |
| The app says the ROM has no valid hypervisor profile | Run `package_vrom.py` or the importer again, they apply the same rules. A hand edited manifest is the usual cause. |
| The app refuses a disk | Android sparse images (`super.img` from a fastboot zip) must be raw. Both tools expand them. |
| Nothing on the kernel console | The command line needs `console=hvc0` and the kernel needs the virtio console. The kernel must be an uncompressed arm64 `Image` or `Image.gz`. |
| Kernel panics unable to mount root, or no init | The initrd is the vendor ramdisk followed by the generic ramdisk. Check that the kernel can unpack the ramdisk's compression (for LZ4, `CONFIG_RD_LZ4`). |
| Init stops finding `super` or `by-name` devices | Cuttlefish normally boots from a GPT disk whose partitions carry names. A bare `super.img` attached as `vda` has no partition names, so first stage mount may fail. Unverified, and the likely first problem. Options are `androidboot.boot_devices` in `--bootconfig-add` and a GPT wrapped disk. |
| Boots to a logo and stops, or services die | SELinux. Use a userdebug build with `androidboot.selinux=permissive` in `--cmdline-add` for the first boots. The kit has no policy for `vinelinkd` yet. |
| The VM runs but the phone shows no picture | `vinelinkd` is not running, `/vine` does not exist, or the kernel has no vsock. The logcat stream (port 5802) and the console tail in the diagnostics show it. |
| The start fails because the command line is too long | The engine caps the whole line at 2000 characters. Shorten the ROM's `cmdline` or the user's extra arguments. |
| Out of space while importing | The `.vrom` and the extracted instance both live on the phone. Use `--compress`, drop `userdata.img`, or free storage. |

## Container profile

The container engine runs the ROM's own init as PID 1 on the phone's kernel, with these things already in place:

| Path | What it is |
|---|---|
| `/system`, `/vendor` | The ROM's images, loop mounted read only. |
| `/data` | A sparse ext4 image created on first start. Its size is the instance's storage setting and only an upper bound on real disk use. |
| `/cache` | 64 MB tmpfs. |
| `/proc`, `/sys`, `/dev` | Fresh mounts. `/proc/sys` and sysrq are read only, `/sys` is read only, `/dev` is a small tmpfs with null, zero, full, random, urandom, tty, fuse, pts, ptmx, console and the binder devices. There is no uevent source, so ueventd has nothing to do. |
| `/dev/binder`, `/dev/hwbinder`, `/dev/vndbinder` | A private binderfs instance when the phone kernel has binderfs, otherwise the Anbox binder devices if present. |
| `/vine` | The instance's shared folder, see below. |
| Network | Own network namespace with `eth0` already addressed (`10.77.<slot>.2/30`) and a default route, NATed by the host. |

The container has its own PID, UTS, IPC, network and mount namespaces and a cgroup. It has no user namespace: guest root is the phone's root.

| File in `/vine` | Direction | Meaning |
|---|---|---|
| `boot.prop` | host to guest | `ro.boot.vine.*` properties (instance, width, height, dpi, ram_mb, root, net_ip, net_gw, net_dns). The engine also merges them into `default.prop` of the ramdisk and into `/proc/cmdline` as `androidboot.vine.*`. |
| `vinefb` | guest to host | The display. 4096 byte header then pixels. Write it with `hwc/vinefb_writer.h`. |
| `agent.sock` | host to guest | Unix socket the guest agent listens on. Input, app list, launch, icons, clipboard. |
| `boot_completed` | guest to host | Created by the guest when Android finished booting. |

Assembling a container ROM:

1. Patch `init` as described in `INIT_PATCH.md` and rebuild the ramdisk.
2. Build the agent: `ANDROID_HOME=$HOME/Android/Sdk sh rom/agent/build_agent.sh`, then copy `rom/agent/build/vine-agent.jar` to `/system/framework/` of the system image.
3. Put `init/init.vine.rc` at the root of the ramdisk as `/init.vine.rc` (the engine sets `ro.hardware` to `vine` when it finds that file, so `init` loads it) and copy `system/etc/vine/*.sh` to `/system/etc/vine/`.
4. Make the ROM's graphics stack write finished frames through `vinefb::Writer`.
5. Pack it with `package_vrom.py` as shown above, without `--hv-kernel`.

Open problems of the container route:

- The first real boot. Nothing proves that a stock Android 10+ userspace gets through `init` without a kernel that has what it expects (binder, ashmem or memfd, the right cgroups).
- SELinux. The kernel's policy is the phone's. A guest `init` that loads its own policy is refused by the engine unless the marker is present, and even a patched `init` has to skip policy loading.
- Android's own networking. `eth0` works at the kernel level, but ConnectivityService only treats it as the default network if the ROM ships Ethernet support. `net.sh` sets addresses and DNS properties, it cannot make the framework adopt the interface.
- Display. No ROM writes `vinefb` yet. The host reader and guest writer match each other, which is all that is proven.
- Guest root is host root. Only run ROMs you trust.

### Hosts without /dev/ashmem

Android 7 and 8 create shared memory through libcutils' `ashmem_*` functions, which open `/dev/ashmem`. Kernels from the Android 14 era onward no longer ship that driver, so such a ROM stops in ART or zygote on a recent phone. The engine detects this (the instance log and the `ro.boot.vine.ashmem` property say `missing`, `device` or `memfd`).

When the phone has no `/dev/ashmem` and the instance setting "Ashmem compatibility" is on, the engine copies `libvine_ashmem.so` (built from `app/src/main/cpp/shim/ashmem_shim.c`) into the instance's shared folder and adds this block to the ramdisk's `/init.vine.rc`:

```
on early-init
    export LD_PRELOAD /vine/shim/libvine_ashmem.so
```

The shim implements `ashmem_create_region`, `ashmem_set_prot_region`, `ashmem_pin_region`, `ashmem_unpin_region`, `ashmem_get_size_region` and `ashmem_valid` on top of `memfd_create`. Pinning always reports "not purged".

Limits:

- The shim is built for the phone's primary ABI. A 32 bit process in a dual ABI ROM cannot load a 64 bit preload, so only 32 bit helper daemons are affected, not zygote64.
- It is only injected when the ROM uses `init.vine.rc`, the file the engine detects for `ro.hardware=vine`.
- It has been tested on a Linux host, not inside a booted Android ROM.

## Contents of this kit

| Path | Purpose |
|---|---|
| `package_vrom.py`, `test_package_vrom.py` | The packer and its tests (`python3 -m unittest test_package_vrom` inside `rom/`). |
| `cuttlefish/import_cuttlefish.py`, `cuttlefish/test_import_cuttlefish.py` | The Cuttlefish importer and its tests (`python3 rom/cuttlefish/test_import_cuttlefish.py`). |
| `INIT_PATCH.md` | The guest additions for the `hv` profile and the init patch for the container profile. |
| `vinelink/` | `vinelinkd`, the guest side of VineLink, with `build_vinelinkd.sh`, `Android.bp` and host tests (`run_tests.sh`). |
| `init/init.vine.rc` | Services `vinelinkd`, `vine-zram`, `vine-net`, `vine-gpu`, `vine-agent` and the boot marker. |
| `system/etc/vine/` | `zram.sh`, `net.sh`, `gpu.sh`. |
| `agent/` | The guest agent. `AgentProtocol.java` is plain Java and unit tested, `VineAgent.java` is the Android side. `build_agent.sh` makes `vine-agent.jar`. |
| `hwc/vinefb_writer.h` | Header only writer for the display file, tested against the host reader. |
