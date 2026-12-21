<div align="center">

<img src="docs/assets/banyanos-banner.png" alt="BanyanOS Banner" width="100%" />

# BanyanOS

**Experimental rootless Android-on-Android virtualization runtime powered by the Banyan Engine.**

[![Status: Experimental Pre-Alpha](https://img.shields.io/badge/status-experimental%20pre--alpha-orange.svg)](https://github.com/kuntal-devrat/BanyanOS/releases)
[![Release](https://img.shields.io/github/v/release/kuntal-devrat/BanyanOS?include_prereleases&label=pre-alpha)](https://github.com/kuntal-devrat/BanyanOS/releases)
[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-blue.svg)](LICENSE)
[![Platform: Android 8.0–16+](https://img.shields.io/badge/host-Android%208.0%E2%80%9316%2B%20(arm64)-34D399.svg)](#requirements)

[**Pre-Alpha Releases**](https://github.com/kuntal-devrat/BanyanOS/releases) · [**Status & Known Issues**](#current-status-honest) · [**Architecture**](#architecture) · [**Build from Source**](#building-from-source) · [**Credits**](#credits--upstream)

</div>

---

> [!WARNING]
> **Experimental Pre-Alpha (`v0.1.0-pre-alpha`).** BanyanOS is under heavy active development. Expect crashes, incomplete subsystems, unpolished UX, and device-specific quirks. **Do not use it for critical data or production workloads.** No ROM images are bundled with this repository or APK.

---

## What is BanyanOS?

**BanyanOS** is a free, open-source (GPL-3.0), ad-free Android app that runs an isolated guest Android operating system directly inside an **unrooted** ARM64 Android phone — with **no root, no Shizuku, no KVM, no AVF, no `userfaultfd`, and no QEMU** required on its rootless **Banyan Engine**.

It is an experimental fork built on top of **[VineOS](https://gitlab.com/Hexadecinull/VineOS/VineOS)** by Hexadecinull, redesigned around a rootless userspace runtime:

- **Zero-JIT native ARM64 guests** (`libvine_urun.so`): guest processes execute directly on the host ARM64 CPU via `seccomp-bpf` syscall interception (`SIGSYS` trap gate) — ideal for **Android 5.1.1+ (`arm64-v8a`)**.
- **32-bit ARM JIT guests** (`libbanyan_a32.so`): powered by **Dynarmic** (ARM32 → ARM64 JIT with `fastmem_pointer`) for legacy **Android 4.4.2 KitKat (`armeabi-v7a`)** guests on 64-bit-only phones that lack AArch32 EL0 hardware.
- **Direct host GPU forwarding** (`HostGpuServer` + paravirtualized `banyan_egl64` / `banyan_gles2` guest ICDs): renders guest `SurfaceFlinger` frames directly onto the host phone's GPU (tested on Mali-G615).
- **Shared guest HALs**: rootless `Binder` broker, `evdev` touch/key forwarding, `AudioFlinger` → `AAudio` audio bridge, `Camera2` HAL, host timezone sync, and local DNS/TCP passthrough.

---

## Current Status (Honest)

Tested on a real unrooted **Android 16 `arm64-v8a` device (Mali-G615, `I2404i`)**:

| Guest Profile | CPU Backend | Status | Verified Highlights |
|---|---|---|---|
| **Android 5.1.1 Lollipop (`arm64-v8a`)** | `libvine_urun.so` (native ARM64 + seccomp) | 🟡 **Boots live to Home Screen** | Live in-app UI, **~60 FPS** Mali-G615 presentation (`glErr=0x0`), touch input, 3-button nav bar, timezone sync, `AudioFlinger` → `AAudio`, `Camera2` HAL, `SYNC_IOC_*` virtual fences, `NETLINK_ROUTE` stub, 10 concurrent `Binder_*` threads, 0 ANRs |
| **Android 4.4.2 KitKat (`armeabi-v7a`)** | `libbanyan_a32.so` (Dynarmic A32 → A64 JIT) | 🟡 **Boots live to Home Screen** | Live in-app UI, Mali-G615 compositing (`glErr=0x0`), Launcher (`+6.8s`), Browser opens (`+5.7s`, no black screen), Recents thumbnails render cleanly (`+580ms`), `SYNC_IOC_*` virtual fences, namespaced abstract Unix sockets, clean session process reaping |
| **Android 7–12+ / Linux / Windows / SteamOS** | Planned (`libvine_urun.so` / Wine+FEX/Box64 profiles) | ⚪ **Experimental / Planned** | Host profiles exist; bootable images not yet verified |

<details>
<summary><b>Screenshot: Android 5.1.1 Lollipop App Drawer running inside BanyanOS</b></summary>
<br />
<p align="center">
  <img src="docs/assets/a5-app-drawer.png" alt="Android 5.1.1 App Drawer inside BanyanOS" width="320" />
</p>
</details>

### Known Issues in `v0.1.0-pre-alpha`

- **Android 5.1.1 Browser (WebView 39):** crashes on `AudioThread` (`SIGSEGV` at fault address `0xb8`).
- **Android 5.1.1 Recents thumbnails:** `SystemUI` renders header-only cards inside the Recents view, even though PNG thumbnails themselves are captured cleanly on disk (`384×384`).
- **A5 ROM stub APKs:** `SpeechRecorder` and `NetSpeed` in the reference Android 5.1.1 ROM image are 5.5 KB stub APKs lacking `classes.dex`/`.odex`.
- **Android 4.4.2 KitKat Browser HTTPS:** Browser opens and renders cleanly without crashing, though legacy Chromium 30 may stall/fail modern HTTPS pages (`https://www.google.com/webhp`) due to outdated TLS/CA support.
- **Android 4.4.2 `NativeCrashListener`:** logs one benign `ndebugsocket` `EADDRINUSE` during `system_server` startup.
- **ICMP `ping`:** guest DNS and TCP work over the host network, while raw ICMP `ping` fails (`connect: Not a data message`) due to Android 16 sandbox restrictions.
- **Unverified latest diff on hardware:** the latest build includes 12 additional Lollipop `libhwui` GLES2 exports (`glStencilFunc`, `glStencilOp`, `glClearStencil`, `glBlendEquation`, `glGenerateMipmap`, `glCopyTexSubImage2D`, `glIsEnabled`, renderbuffers), cached `GL_UNPACK_ALIGNMENT`, and an `adev_get_input_buffer_size` fix compiled cleanly but not yet re-tested on device.

---

## Architecture

```mermaid
flowchart TB
    subgraph Host["Host Android App (unrooted, Android 8.0–16+ arm64-v8a)"]
        UI["Jetpack Compose UI\n(VMDisplayScreen, Files, Controls)"]
        GPU["HostGpuServer\n(EGL / GLES on host GPU)"]
        Audio["AAudio Output Bridge"]
        Cam["Host Camera2 Bridge"]
        Input["Touch / Key / Nav Input"]
        Binder["Userspace Binder Broker"]
    end

    subgraph Guest5["Guest: Android 5.1.1 (arm64-v8a)"]
        URun["libvine_urun.so\n(Native ARM64 + seccomp SIGSYS gate)"]
        EGL64["banyan_egl64 / banyan_gles2\n(Paravirtualized ICDs)"]
        HAL64["banyan_hw64\n(audio / camera HALs)"]
    end

    subgraph Guest4["Guest: Android 4.4.2 (armeabi-v7a)"]
        Dyn["libbanyan_a32.so\n(Dynarmic A32→A64 JIT + fastmem)"]
    end

    URun --> Binder
    URun --> Input
    EGL64 --> GPU
    HAL64 --> Audio
    HAL64 --> Cam
    Dyn --> Binder
    Dyn --> GPU
    GPU --> UI
```

### Key Directories

| Path | Description |
|---|---|
| `app/src/main/java/com/hexadecinull/vineos/` | Kotlin / Jetpack Compose app, ViewModels, `BanyanEngine`, `BanyanSession`, UI |
| `app/src/main/cpp/userland/urun_main.cpp` | Native ARM64 seccomp guest runner (`libvine_urun.so`), VFS, Binder & ioctl routing |
| `app/src/main/cpp/userland/dynarmic_a32_runner.cpp` | 32-bit ARM Dynarmic JIT runner (`libbanyan_a32.so`) |
| `app/src/main/cpp/userland/banyan_gpu_server.h` | Host EGL/GLES command server |
| `app/src/main/cpp/guest_gpu/` | Paravirtualized guest `libEGL_banyan.so` / `libGLESv2_banyan.so` ICDs |
| `app/src/main/cpp/guest_audio/`, `guest_camera/` | Paravirtualized guest Audio & Camera HALs |
| `app/src/main/assets/banyan_egl64/`, `banyan_hw64/` | Prebuilt 64-bit guest ICDs and HALs (NDK 28, `aarch64-linux-android21`) |
| `docs/assets/` | Project logo, README banner, and verified screenshots |

> Note: Internal Kotlin package namespace (`com.hexadecinull.vineos`) is retained for JNI compatibility and clean upstream attribution. The installable application ID for BanyanOS is `com.banyanos.app` (`.debug` for debug builds).

---

## Requirements

- **Host OS:** Android 8.0 (API 26) or newer (tested primarily on Android 16 ARM64)
- **CPU:** `arm64-v8a` recommended (required for zero-JIT ARM64 guests and `fastmem` JIT)
- **Privileges:** None required for Banyan Engine (root / Shizuku remain optional for legacy container/hypervisor paths)
- **ROMs:** User-supplied compatible rootfs / `.vrom` images (not included)

---

## Building from Source

Prerequisites:
- JDK 17
- Android SDK (compileSdk 37, targetSdk 37)
- Android NDK + CMake 3.22.1

```bash
git clone https://github.com/kuntal-devrat/BanyanOS.git
cd BanyanOS

# Build arm64-v8a debug APK (recommended for local testing)
bash ./gradlew :app:assembleDebug \
  -Pandroid.injected.build.abi=arm64-v8a \
  -Pandroid.injected.testOnly=false
```

The built APK is written to:
`app/build/intermediates/apk/debug/app-debug.apk`

> Use `bash ./gradlew` if `gradlew` lacks executable permissions in your checkout.

---

## Credits & Upstream

BanyanOS is proudly built on top of open-source work:

- **[VineOS](https://gitlab.com/Hexadecinull/VineOS/VineOS)** by **Hexadecinull** — upstream project foundation (GPL-3.0)
- **[Dynarmic](https://github.com/azahar-emu/dynarmic)** — ARM dynamic recompiler used for 32-bit ARM translation
- **[AOSP](https://source.android.com/)**, **[Jetpack Compose](https://developer.android.com/jetpack/compose)**, **[Hilt](https://dagger.dev/hilt/)**, **[Room](https://developer.android.com/training/data-storage/room)**, **[OkHttp](https://square.github.io/okhttp/)**, **[Coil](https://coil-kt.github.io/coil/)**
- BanyanOS logo and banner generated with **Gemini**.

---

## License

BanyanOS is free software licensed under the **GNU General Public License v3.0**. See [LICENSE](LICENSE) for the full license text.

- Upstream project: [Hexadecinull/VineOS](https://gitlab.com/Hexadecinull/VineOS/VineOS)
- BanyanOS repository: [kuntal-devrat/BanyanOS](https://github.com/kuntal-devrat/BanyanOS)
