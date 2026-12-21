# Guest additions for VineOS ROMs

A VineOS ROM needs a few pieces inside the Android image. Part 1 covers the `hv` profile (Cuttlefish arm64 in a virtual machine), which is the main path. Part 2 covers the older container profile, where Android's `init` also has to be taught that it does not own the machine.

**Everything here is a sketch. None of it has been applied to a real AOSP tree, booted, or run on a real phone.** Function, module and file names come from AOSP and move between releases, so treat this as a map and not as a diff to apply.

## Part 1: the hv profile

### What goes where

| Piece | Source in `rom/` | Destination in the image |
|---|---|---|
| `vinelinkd` | `vinelink/` | `/system/bin/vinelinkd` |
| `init.vine.rc` | `init/init.vine.rc` | `/system/etc/init/init.vine.rc` (init imports it on its own) |
| `zram.sh`, `net.sh`, `gpu.sh` | `system/etc/vine/` | `/system/etc/vine/` |
| `vine-agent.jar` | built from `agent/` | `/system/framework/vine-agent.jar` |
| HWC writer (optional) | `hwc/vinefb_writer.h` | compiled into the HWC or composer service |

### 1. Add the files to the build

Put this repository at `vendor/vineos` in the AOSP tree (the include path in `vinelink/Android.bp` assumes it), then add to the product makefile of `aosp_cf_arm64_only_phone` or your own product:

```
PRODUCT_PACKAGES += vinelinkd
PRODUCT_COPY_FILES += \
    vendor/vineos/rom/init/init.vine.rc:$(TARGET_COPY_OUT_SYSTEM)/etc/init/init.vine.rc \
    vendor/vineos/rom/system/etc/vine/zram.sh:$(TARGET_COPY_OUT_SYSTEM)/etc/vine/zram.sh \
    vendor/vineos/rom/system/etc/vine/net.sh:$(TARGET_COPY_OUT_SYSTEM)/etc/vine/net.sh \
    vendor/vineos/rom/system/etc/vine/gpu.sh:$(TARGET_COPY_OUT_SYSTEM)/etc/vine/gpu.sh
```

The agent jar is built outside the tree and copied in as a prebuilt (`vine-agent.jar` into `$(TARGET_COPY_OUT_SYSTEM)/framework/`), see step 3. Without a tree you can unpack `super.img` with `lpunpack`, edit the partition images (ext4 can be mounted read write, erofs has to be extracted and rebuilt with `mkfs.erofs`) and repack with `lpmake`. That route is slower and easy to get wrong, building in the tree is better.

### 2. vinelinkd

`vinelinkd` is one static C file with no libc++. Two ways to build it:

```
# in the tree: PRODUCT_PACKAGES += vinelinkd, using rom/vinelink/Android.bp
# standalone with the NDK:
ANDROID_NDK_HOME=$HOME/Android/Sdk/ndk/27.0.12077973 sh rom/vinelink/build_vinelinkd.sh rom/vinelink/build
```

`ARCH=aarch64` is the default. Host tests (gcc, ASan, UBSan, an AF_UNIX end to end run against a fake phone) run with `sh rom/vinelink/run_tests.sh`. They do not prove it works inside a booted Android.

It serves three vsock ports: 5800 frames, 5801 a byte bridge to `/vine/agent.sock`, 5802 `logcat -v threadtime`. Its screen source is `/vine/vinefb` when the HWC writer wrote it, otherwise `/system/bin/screencap` at a low rate, which needs no ROM changes. `vinelinkd --selftest` runs its internal checks.

### 3. The agent

```
ANDROID_HOME=$HOME/Android/Sdk sh rom/agent/build_agent.sh
```

Copy `rom/agent/build/vine-agent.jar` to `/system/framework/`. The agent listens only on `/vine/agent.sock`. The phone reaches it through the vinelinkd bridge on vsock 5801, so there is no TCP port and nothing to open in the guest firewall.

### 4. What init.vine.rc starts

| Service | Started | Does |
|---|---|---|
| `vinelinkd` | `on boot` | Streams the screen, bridges the agent socket and logcat to the phone over vsock. |
| `vine-zram` | `on boot` | Runs `zram.sh`, which sets up zram swap from `ro.boot.vine.zram` (MB, 0 or empty means none, capped to the guest's RAM). |
| `vine-gpu` | `on boot` | Runs `gpu.sh`, which picks the hwui renderer from `ro.boot.vine.gpu` and applies `ro.boot.vine.perf`. |
| `vine-agent` | `sys.boot_completed=1` | The input and app control agent, runs under `app_process`. |
| `vine-net` | `sys.boot_completed=1` | Runs `net.sh`, a no-op unless `ro.boot.vine.net_ip` is set. |
| `vine-boot-marker` | `sys.boot_completed=1` | Writes `/vine/boot_completed`. |

All services are `disabled` and started by the triggers above, so a ROM that already has its own services is not changed by importing the file.

### 5. The /vine directory

The guest has to provide `/vine`. `init.vine.rc` runs `mkdir /vine 0755 root root` on `post-fs`, which works where `/` is the ramdisk's writable rootfs, as on Cuttlefish. If `/` is read only on your ROM, create the directory inside the ramdisk or move the path, and change it in `vinelinkd` (`--fb`, and the agent socket in `VineAgent.java`) and in the HWC writer together.

### 6. Boot properties

The engine puts these on the kernel command line, Android turns `androidboot.*` words into `ro.boot.*` properties:

| Command line word | Property | Read by |
|---|---|---|
| `androidboot.vine.display=<w>x<h>@<dpi>` | `ro.boot.vine.display` | `vinelinkd` reads the dpi from `/proc/cmdline`, the size comes from the frame source |
| `androidboot.vine.zram=<mb>` | `ro.boot.vine.zram` | `zram.sh` |
| `androidboot.vine.gpu=<backend>` | `ro.boot.vine.gpu` | `gpu.sh` |
| `androidboot.vine.perf=<profile>` | `ro.boot.vine.perf` | `gpu.sh` |
| `androidboot.vine.fps_cap=<n>` | `ro.boot.vine.fps_cap` | `gpu.sh` |

`net.sh` additionally reads `ro.boot.vine.net_ip`, `net_gw`, `net_dns`, `net_prefix` (default 30) and `net_if` (the virtio interface name, found by itself when empty). The hv command line the app builds today does not set those, so on Cuttlefish the guest's own networking (virtio-net with DHCP style setup) is used and `net.sh` exits without doing anything.

Android only imports `androidboot.*` words from the command line, or from the bootconfig when the kernel has `CONFIG_BOOT_CONFIG` and the command line contains `bootconfig`. The Cuttlefish importer takes care of that, see `README.md`.

### 7. The optional HWC writer

`hwc/vinefb_writer.h` is a header only C++ class. Call `vinefb::Writer::create(width, height, vinefb::RGBA_8888)` once the output size is known, then write each finished frame. It creates `/vine/vinefb` (a 4096 byte header, then pixels) and `vinelinkd` picks it up by itself. It is cheaper and exact compared with `screencap`, but nothing has to be patched for a first boot.

### 8. Kernel and SELinux

The kernel needs virtio-blk, virtio console (`hvc0`), virtio-vsock and initramfs decompression for the ramdisk's compression. Cuttlefish GKI kernels have those, zram is optional.

SELinux is not handled by this kit. For a first boot use a userdebug build in permissive mode. An enforcing build needs sepolicy for `vinelinkd` (vsock sockets, `/vine`, running `screencap` and `logcat`) and for the agent, and that policy has not been written.

### 9. Verify

1. `adb shell ls -l /system/bin/vinelinkd /system/etc/init/init.vine.rc` on a Cuttlefish boot, or check the files in the unpacked image.
2. In the app create an instance from the ROM and start it, then open Show diagnostics. The tail of the kernel console shows whether the services started.
3. A picture means `vinelinkd` is up. Input and the app list mean the agent is up. If both are missing see the troubleshooting table in `README.md`.

## Part 2: making Android's init container aware

This is only for the container profile. Stock `init` assumes it owns the machine. In a container instance it does not, and one thing is dangerous: it loads its SELinux policy into the kernel it runs on, and that kernel is the phone's. The engine therefore refuses to start an `init` that does not contain this marker:

```
VINE_CONTAINER_INIT_V1
```

The marker is only a promise, the patch below is what keeps it.

### 1. Embed the marker

Keep the string in the binary, for example `const char kVineMarker[] = "VINE_CONTAINER_INIT_V1";` that `main()` reads through a `volatile` pointer so the linker keeps it. The engine scans the first megabytes of `/init` for it.

### 2. Detect the container

```
static bool InVineContainer() {
    return access("/vine/boot.prop", R_OK) == 0;
}
```

The engine writes that file before init starts, so its presence is a reliable test.

### 3. Skip what the engine already did

When `InVineContainer()` is true, init should:

| Stock behaviour (file) | In a container |
|---|---|
| First stage mounts tmpfs `/dev`, `/proc`, `/sys` and the fstab partitions (`first_stage_init.cpp`, `first_stage_mount.cpp`) | Skip it. They are mounted. Go straight to the second stage. |
| Re-exec into the second stage (`first_stage_init.cpp`) | Call `SecondStageMain` directly. |
| Load and enforce SELinux policy (`selinux.cpp`, `SetupSelinux`, `SelinuxInitialize`) | Skip completely. Do not call `security_load_policy` or `setenforce`. |
| Restore file contexts (`SelinuxRestoreContext`) | Skip. |
| Cold boot and ueventd (`ueventd.cpp`, `uevent_listener.cpp`) | Skip. There is no uevent source and the engine created the device nodes. |
| Mount `/dev/pts`, `/proc`, `/sys`, `/dev/cpuctl` and cgroups in the early mount code (`mount_handler.cpp`, `init.cpp`) | Skip existing mounts, keep cgroup setup but tolerate failure. |
| Set `kernel.*` sysctls and write to `/proc/sys` (`init.rc` and the `write` actions) | These fail on the read only `/proc/sys`. Remove or ignore the failures. |
| `sys.powerctl` shutdown and reboot (`reboot.cpp`) | Do not call `reboot(2)`. Exit init instead. PID 1 leaving ends the guest and the host shows the instance as stopped. |

### 4. Boot properties

The engine puts `ro.boot.vine.*` into the ramdisk's `default.prop` and `/proc/cmdline`. Nothing extra is needed. Android's `ro.boot.*` import from the kernel command line already picks up the `androidboot.vine.*` words.

### 5. Services a container lacks

| Service | Typical fix |
|---|---|
| `ueventd` | Remove from init.rc. |
| `healthd`, `vold` | Stub or remove. `vold` needs block devices the guest does not have. |
| `bootanim` | Keep, it writes through the display. |
| Anything touching `/dev/graphics/fb0` | Replace with `vinefb`, see `hwc/vinefb_writer.h`. |

The `vinelinkd` and vsock parts of Part 1 are for the hv profile. A container instance keeps using the shared folder files described in `README.md`, plus the agent and `zram.sh` where the phone kernel supports them.

### 6. Verify

1. `strings out/target/product/*/ramdisk/init | grep VINE_CONTAINER_INIT_V1`
2. In the app, create an instance from the ROM and start it. Show diagnostics on the instance screen includes the tail of the boot log with init's console output.
3. The agent answering `ping` means userspace reached `sys.boot_completed`.
