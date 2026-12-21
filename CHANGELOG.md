# Changelog

## 0.3.0 (in progress)

### Added

- The Vine Engine, a hypervisor engine that replaces the emulated one. A ROM with an `hv` profile boots as a
  hardware accelerated virtual machine with its own kernel through the Android Virtualization Framework (no root
  after a one time `pm grant` of `MANAGE_VIRTUAL_MACHINE` and `USE_CUSTOM_VIRTUAL_MACHINE` over ADB or Shizuku) or
  through crosvm on `/dev/kvm`, `/dev/gzvm` or `/dev/gunyah` (root). Engine modes are Automatic, Container and
  Hypervisor, with the AVF and crosvm backends picked by a planner that explains what a phone refuses.
- A device tuner and SoC catalog that read the chip, hypervisor, memory and page size and recommend cores, memory,
  resolution and zram for any phone.
- VineLink, a screen channel from the guest to the app over vsock: LZ4 tiles into a shared framebuffer with dirty
  rectangles, then the existing software, OpenGL ES and Vulkan presenters. `vinelinkd` is the guest daemon, and the
  guest agent carries input and app control.
- The ROM kit speaks the new engine: `package_vrom.py --hv-*`, a Cuttlefish importer (`rom/cuttlefish`) for boot
  image versions 3 and 4 and bootconfig, `init.vine.rc`, `vinelinkd` and the helper scripts, `rom/INIT_PATCH.md`.
- Cross ABI planning. Every ABI of a ROM gets a route (native, 32-bit compatible, bridged or unavailable), shown as
  chips on the ROM screens, and the manifest has an `abi` section.
- Vine Translate (`app/src/main/cpp/xlate`), a portable user mode translator for apps built for another CPU: the core
  (process model, threads, signals, system calls translated by name, ELF loader, thunks), the `vinex` command line
  runner and an interpreter for 32-bit ARM state. It is checked by 3294 unit checks, 64 real programs built with eight
  compiler option sets that must print the same as host builds, and a differential test against Unicorn on random
  instructions. Thumb-2, VFP, NEON, x86 and the glue that plugs it into a ROM come next.
- A shorter first start with a check of what the phone can do, an About page with more details and a device report
  button, and What's new as a bottom sheet opened from About.
- Developer options unlock: tapping the version tag in About 10 times turns the Terminal, Developer and Debug settings
  on or off, in release builds too.
- Userland engine groundwork (`app/src/main/cpp/userland`): a seccomp trap gate that answers system calls in user
  space, handles threads, signal masks and fork, and a probe that runs inside the app. The engine self test shows
  a "Userland gate" row and the device report carries the probe output. The engine cannot boot a ROM yet, and
  "Force the backend" in Debug settings has a Userland entry that only explains what is missing.
- CI jobs for every host test entry point, and a style check for em dashes and multi-line comments
  (`scripts/ci/check_style.py`).
- An own Wireless debugging client (`app/src/main/java/com/hexadecinull/vineos/adb`) that pairs with the phone's
  Wireless debugging service (SPAKE2, TLS, mDNS discovery, the pairing code typed into a notification) and runs the
  `pm grant` of the two virtual machine permissions. The Vine Engine can be set up without Shizuku or a computer on
  Android 11 and newer, under Settings, Engine and privileges.
- 31 languages. Seventeen were added: Turkish, Indonesian, Romanian, Swedish, Danish, Norwegian Bokmal, Finnish,
  Ukrainian, Vietnamese, Albanian, Estonian, Lithuanian, Latvian, Serbian, Thai, Hindi and Bengali.
- The Userland probe starts with a clean signal mask. Android's runtime leaves SIGUSR1, SIGQUIT and SIGPIPE blocked
  in the app and a spawned process inherits that, which made the signal checks fail on a POCO X7 Pro. The probe has
  twelve checks then (`signal_raw` and `signal_raise` are separate), prints `diag.*` lines when a check fails and
  has a `blocked` mode that reproduces the inherited mask on a host.
- Userland stage U1, a user space ELF loader (`userland/loader.c`). It loads static, static-pie and dynamic programs
  into the gated process, builds the initial stack, and answers `execve` inside the SIGSYS handler so a guest can exec,
  run shebang scripts and spawn shells with the gate intact. The gate converts `vfork` and fork-like `clone` calls to
  plain forks. The probe has fourteen checks now (`loader_start` and `loader_exec` run tiny embedded guests), a new
  `libvine_urun.so` runs one program under the gate, and the host test script runs a guest program as three build
  kinds plus a shell pipeline and a shebang script. This is host tested on x86_64 only.
- Rewritten documentation for the 0.3.0 engines: the architecture, the VineLink wire format, the Userland engine,
  the ROM integration contract, the usage, building and troubleshooting guides, and the policies.

### Changed

- The website now lives on its own domain, `vineos.hexadecinull.indevs.in`, on top of the GitLab Pages
  site. The README, the website (canonical link, `og:url`, `robots.txt`,
  `sitemap.xml`), the documentation and the About screen link point to it.
- The ROM store moved to the VineOS Android ROMs project on SourceForge. The app
  and the website read `manifest.json` from there, and every ROM download is a
  SourceForge link that redirects to a mirror. The Cloudflare Worker and tunnel
  route for `/roms` are no longer needed. Downloads are still checked against the
  SHA-256 in the manifest, and a web page sent instead of a ROM file is refused
  with a clear message.
- `scripts/generate_manifest.py` writes SourceForge links by default and copies the
  ABI fields of a ROM into the store manifest.
- Version 0.3.0 (version code 5). New dependencies: AndroidHiddenApiBypass and the profile installer.
- Settings no longer has a Legal section, it lives in About. Open source licenses list crosvm, AOSP, LZ4 and
  AndroidHiddenApiBypass.
- ROMs that need another CPU architecture than the phone no longer run through emulation, their apps go through
  Vine Translate once it is finished.
- Code cleanup: comments are one line, the CI no longer runs the QEMU build.

### Removed

- QEMU: the system and user mode engines, the VNC display bridge, the QMP control, the firmware assets, the
  `scripts/qemu` build and its CI jobs, `rom/ANDROID_X86.md`, and the virtio serial path of the guest agent.

## 0.2.5

### Added

- A second engine that needs no root. ROMs that carry a virtual machine profile
  (`vm` in the manifest, see the ROM kit) boot as a QEMU system emulator
  running inside the app's own process: no root, no Shizuku and no computer.
  The disks, display, input, network and a guest agent channel are virtio
  devices, the display is a VNC stream over a Unix socket that a native RFB
  bridge turns into frames, and the machine is controlled over QMP. 32 bit ARM
  guests run on the 64 bit ARM QEMU program with a `cortex-a15` CPU, so they
  work on arm64 phones that dropped 32 bit support.
- Guests for every Android generation, not only recent ones. Besides the virtio
  ARM `virt` machine, a ROM can pick x86 (`pc`, `q35`, 32 and 64 bit), plain PC
  hardware (IDE disks, VGA, e1000, PS/2 and USB input) that boots a disk or an
  ISO like a computer, which covers Android-x86 releases, and the old ARM
  boards `versatilepb` and `realview-eb` with SCSI disks for kernels from before
  `virt` existed. `package_vrom.py` gets `--vm-boot`, `--vm-devices`,
  `--vm-machine`, the `x86_64` and `x86` architectures and `:cdrom` disks. The
  support table is in the ROM kit README, and it describes what the engine can
  start, not tested ROMs.
- The QEMU firmware files (PC BIOS, VGA ROMs, the VNC keymap) ship in the
  app's assets and are unpacked once per QEMU version. QEMU is started with
  `-L` pointing at them, without which it could not open its display or boot a
  PC machine.
- Engine choice in Settings, Engine and privileges: Automatic (the container
  engine when root or Shizuku with root can start it, the virtual machine
  otherwise), Container, or Virtual machine.
- `.vrom` packages can carry the virtual machine profile
  (`package_vrom.py --vm-kernel`): arch, kernel, ramdisk, disks, kernel command
  line, CPU model and a PCI or MMIO virtio transport.
- Root detection by asking for root. VineOS runs `su -c id` and reads the
  answer, so KernelSU, KernelSU Next, SukiSU Ultra and APatch (whose `su` can
  be a kernel redirect with no file at all) and Magisk (which only prompts when
  a process really runs `su`) are all found and named. When root is refused the
  message says what to do for the manager that is installed, for example
  switching VineOS on in its Superuser list. A grant is remembered for two
  minutes so that starting several instances does not prompt again.
- Shizuku forks are recognised (the-dj-chi keeps the original package name and
  is told apart by its version name), and a server with no visible app, such as
  Sui or a stealth mode fork, is found through the live binder.
- Android tuning for long background runs, applied through root or Shizuku with
  the commands that fit the Android version: the phantom process limit, battery
  optimisation, background and standby restrictions. On Android 14 and newer
  the "Disable child process restrictions" switch in Developer options is
  explained.
- Developer options (Settings, Developer): display statistics over the guest
  screen, translation cache size, extra QEMU arguments (options VineOS owns are
  refused), and a check that runs the bundled QEMU for each architecture and
  shows its version.
- More debug settings. Debug builds can force a display presenter, simulate a
  refused root request, disable the guest agent and trace the display link, and
  have new tools: root probe, root manager and tuning logs, graphics probe,
  machine engine check, Shizuku refresh, settings dump and resets.
- Eight languages: Polish, Hungarian, Portuguese, Arabic, Dutch, Italian,
  Japanese and Korean. French, Spanish, Chinese, Russian and German were
  completed for every new string. Arabic mirrors the interface.
- About: What's new, credits, a link to the changelog, and the real Discord
  logo on the Discord button.
- `scripts/qemu`: a build script that makes `libqemu_system_aarch64.so`,
  `libqemu_system_x86_64.so`, `libslirp.so` and the firmware files for
  arm64-v8a. The `qemu-libs` CI job runs it on every pipeline, resolves the
  newest stable QEMU release on its own (no edit per update), checks the source
  tarball against the QEMU release signing key and falls back to the pinned
  known good version when the newest one fails to build. A build is cached in
  the project's package registry per QEMU version and recipe, so most pipelines
  take a minute instead of an hour. `build-debug`, `nightly` and
  `release-build` use the result; the release fails without it, the other two
  build without it and warn. The manual `qemu-android` job stays for anyone who
  only wants the libraries. Other downloads are checked against
  `checksums.sha256`, which the job records and publishes for review.
- More animation: the bottom bar icons grow with a spring when selected, and
  rows and sections animate when their text changes.
- `rom/ANDROID_X86.md`: a step by step build of an Android 7.1.2 `.vrom` that
  boots without root, from Android-x86 7.1-r5 (the ISO as it is, or an image
  installed once on a computer). `package_vrom.py --compress` deflates the
  files, because it stores them as they are by default and an installed disk
  image is mostly empty.

### Changed

- The ROM documentation no longer says ROMs target the `ranchu` board. Google's
  emulator system images need the emulator's own goldfish and ranchu hardware,
  which upstream QEMU does not have, so they boot in neither engine. The ROM kit
  README and the FAQ say so and list which images can be a ROM.
- The message for a ROM with no virtual machine profile ends with "so it cannot
  boot without root" instead of "without them".

- Vulkan is stable. It is no longer tagged Experimental anywhere, and Automatic
  picks it where a native probe found a GPU that can present to a window, with
  OpenGL ES and software as fallbacks. The presenter recreates its swapchain
  when the surface is out of date, suboptimal or resized, and a lost device or
  surface is rebuilt up to three times before the next presenter takes over.
- Headers are pinned to the top of the screen on every tab. The Instances tab
  showed a large gap between the status bar and the title, because the root
  scaffold padded the content by the status bar height and every screen then
  added its own large app bar. Each screen's pinned bar now owns the inset.
- Navigation transitions no longer fold the outgoing screen inwards. Tab
  switches slide and fade in the direction of the tab, and going back mirrors
  going forward.
- AArch32 detection weighs its evidence in a fixed order: the vendor's ABI
  list, the kernel's list of AArch32 capable CPUs, the `ID_AA64PFR0_EL1` EL0
  field, and only then the `/proc/sys/abi` knobs, which exist even on kernels
  of SoCs that dropped 32 bit.
- Starting the container engine through su asks for root first and stops with
  the reason when it is refused, instead of failing later with a generic error.

### Fixed

- A root manager whose `su` is a kernel redirect (KernelSU, APatch) could be
  taken for "no root" because no `su` file exists. Having the manager installed
  now counts, and the answer to a real root request decides.

## 0.2.0

### Fixed

- The three CI jobs: two Kotlin compile errors (`AnimatedVisibility` inside a
  `Box` in a `Column`, and `conflate()` on a `StateFlow`), the ktlint violations
  (lines over 140 characters, import order, multi line `if` without braces and
  a few more), and the unit tests that could not compile because of them.
- Creating an instance whose folder already existed deleted that folder when
  the check failed. It now only removes what the call created.
- A failure while preparing an instance start left it on "Booting" forever. It
  is now reported and the status goes to the error state.
- A ROM import that failed halfway left a partial file in the ROM folder.
- `DownloadProgress.progressFraction` could go above 1.
- The app no longer crashes when an instance fails to start right away. The
  foreground service was stopped while Android still waited for
  `startForeground` (`ForegroundServiceDidNotStartInTimeException`). The service
  now enters the foreground in `onCreate` and the app waits for that before it
  stops it. The real failure reason is shown instead.
- The ROM size in the ROMs list is shown horizontally again. The chips now sit
  in a full width flow layout and never wrap their text.
- The per-instance root toggle now reaches the guest. It was hard-coded to on.
- Shizuku could not be detected on Android 11 and newer (missing package
  visibility). Added `<queries>`.
- The QEMU binary check read the whole file to inspect 20 bytes and rejected
  32 bit builds. It now reads the ELF header only and validates architecture
  and static linking.
- Updating no longer risks wiping the instance list: the Room database has a
  real 1 to 2 migration.
- The window background was a cream color that clashed with the green theme.

### Added

- Host side display presenters: OpenGL ES (EGL, one textured quad) and Vulkan
  (staging buffer, copy and blit to a swapchain, no shaders) next to the old
  software path. The graphics backend setting now also chooses how the phone
  draws guest frames, and a presenter that cannot start or keeps failing falls
  back to the next one (Vulkan, OpenGL ES, software).
- Vulkan is offered only on phones where a native probe found a GPU that can
  present to a window, and it is tagged **Experimental** in every place it can
  be chosen. It is opened with `dlopen`, so the app still runs without Vulkan.
- Short comments on the classes, protocols and non obvious functions of all
  three repositories, for people new to the code.
- Run the helper through Shizuku (as root or as the ADB shell user) with a
  namespace capability precheck, Shizuku fork support (extra package names),
  and a Wireless debugging guide with live status.
- A memfd based ashmem shim so Android 7 and 8 ROMs can run on kernels without
  `/dev/ashmem`.
- Device identity (spoofing) per instance: brand, manufacturer, model,
  codename, product, marketing name, board, platform, serial, Android ID,
  device name, build ID, display ID, incremental, security patch and
  fingerprint, with presets.
- Graphics backend choice (automatic, OpenGL ES, Vulkan, software), frame rate
  limit and performance profile, passed to the guest.
- Terminal (app, host and guest targets) and a log viewer with filters, save
  and share, plus a diagnostic report.
- Background keep-alive, battery optimization shortcuts and OEM autostart links.
- First run setup: language, theme, permissions, privileged access, agreement.
- User Agreement and Privacy Policy, readable in the app.
- Languages: English, French, Spanish, Chinese, Russian, German.
- Appearance: dark mode switch with an options sheet (AMOLED), seven accent
  colors, Material You, animation level.
- New instance screen with a built in ROM picker and performance presets.
- About page with a More page for the technical details.
- QEMU binfmt flags `OCFP` with fallback, QEMU version and capability report.
- Debug builds: a Debug settings page and a service stress test.

### Changed

- A complete, consistent Material 3 color scheme built from the brand palette.
  The old one left the surface container roles at Material's purple tinted
  defaults.
- New navigation transitions, list and press animations.
- cgroup limits: memory headroom, `memory.high`, CPU weight by profile.
- Removed `largeHeap`, added `uiMode` handling so a system theme change does
  not recreate the activity (and tear down the display surface).
