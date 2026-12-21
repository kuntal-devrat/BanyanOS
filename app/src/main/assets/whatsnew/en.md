## 0.1.0-pre-alpha (Experimental)

### First BanyanOS Pre-Alpha Release

- Rebranded from upstream [VineOS](https://gitlab.com/Hexadecinull/VineOS/VineOS) to **BanyanOS** (GPL-3.0) with a new rootless **Banyan Engine**.
- **Android 5.1.1 Lollipop (`arm64-v8a`)** boots live inside the app UI with zero-JIT native execution (`libvine_urun.so` + seccomp) at up to **60 FPS** on Mali-G615 GPUs, with working touch, navigation bar, timezone sync, `AudioFlinger`→`AAudio` audio bridge, and `Camera2` HAL.
- **Added in this build:** `EGL_ANDROID_native_fence_sync` / `SYNC_IOC_*` virtual fences, `NETLINK_ROUTE` stub for Chromium/WebView, 12 missing Lollipop `libhwui` GLES2 exports + cached `GL_UNPACK_ALIGNMENT`, and `adev_get_input_buffer_size` fix.
- **Experimental / Known Issues:**
  - Android 5.1.1 Browser (WebView 39) crashes on `AudioThread` (`SIGSEGV` at `0xb8`).
  - Recents `TaskViewThumbnail` renders header-only cards inside A5 `SystemUI` (PNG thumbnails themselves capture cleanly on disk).
  - `SpeechRecorder` and `NetSpeed` APKs in the reference A5 ROM image are 5.5 KB stub APKs without dex/odex.
  - Android 4.4.2 KitKat (A32 Dynarmic JIT) currently hits `Message: Should raise coproc exception here` (`libc++abi: terminating`) at 84% (`Scanning system packages...`).
  - Network DNS/TCP works, while ICMP `ping` fails under Android 16 sandbox restrictions.
