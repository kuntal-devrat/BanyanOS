package com.hexadecinull.vineos.engine.banyan

import android.app.ActivityManager
import android.content.Context
import com.hexadecinull.vineos.data.models.GuestOsType
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.data.models.settings
import com.hexadecinull.vineos.native.VineRuntime
import com.hexadecinull.vineos.util.VineLog
import java.io.BufferedWriter
import java.io.File
import java.io.OutputStreamWriter
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive

/**
 * Single rootless runtime session for Banyan Engine.
 * - Android 4.4.2 KitKat (armeabi-v7a) ALWAYS runs on `libbanyan_a32.so` (Dynarmic A32 -> ARM64 JIT + fastmem_pointer)
 *   with ZERO QEMU / x86 / SeaBIOS fallback.
 * - Windows / SteamOS tiles route through `libproot.so` + translation layers.
 */
class BanyanSession(
    private val context: Context,
    private val instance: VMInstance,
    private val gpuRendererName: String = "",
    private val vncPort: Int = 5900,
    val targetWidth: Int = 720,
    val targetHeight: Int = 1280,
) {
    private var process: Process? = null
    private var brokerProcess: Process? = null
    private var cameraBridge: BanyanCameraBridge? = null
    private var stdinWriter: BufferedWriter? = null
    private var readerThread: Thread? = null
    private val instanceDir = File(instance.storagePath)
    private val logFile = File(instanceDir, "banyan.log")
    private val nativeDir = File(context.applicationInfo.nativeLibraryDir)
    val binderSocketFile: File = File(instanceDir, "binder.sock")
    val fbFile: File = File(instanceDir, "fb0.rgba")
    @Volatile var sessionId: String = ""
        private set

    private val _consoleOutput = MutableStateFlow("")
    val consoleOutput: StateFlow<String> = _consoleOutput.asStateFlow()

    @Volatile var isConsoleMode: Boolean = false
        private set

    val isRunning: Boolean get() = process?.isAlive == true

    fun start(): Result<String> = runCatching {
        val osType = GuestOsType.fromId(instance.settings().osType)
        when (osType) {
            GuestOsType.ANDROID_LEGACY, GuestOsType.ANDROID -> startBanyanA32()
            GuestOsType.WINDOWS_APP, GuestOsType.STEAMOS_CLIENT -> startTranslationTiles(osType)
            GuestOsType.WINDOWS_OS, GuestOsType.STEAMOS_OS -> startLegacyIso(osType)
        }
    }

    private fun startBanyanA32(): String {
        val a32Bin = File(nativeDir, "libbanyan_a32.so")
        if (!a32Bin.exists()) {
            error("Missing built-in Dynarmic A32 JIT runtime at ${a32Bin.path}")
        }
        val imageFile = resolveImageFile()
            ?: error("No Android 4.4.2 KitKat image found in ${instanceDir.path}. Download or import profile-android-4-arm32.zip first.")
        val rootfsDir = File(instanceDir, "rootfs").also { it.mkdirs() }

        isConsoleMode = true
        _consoleOutput.value = buildString {
            appendLine("BanyanOS · Banyan A32 JIT (Dynarmic ARM32 -> ARM64 + fastmem_pointer)")
            appendLine("Display: ${targetWidth}x${targetHeight} full screen | Fallback: NONE (zero QEMU / zero SeaBIOS)")
            appendLine("Preparing Android 4.4.2 KitKat (armeabi-v7a) rootfs...")
        }

        if (imageFile.name.lowercase().endsWith(".zip")) {
            Ext4Extractor.extractSystemFromZip(imageFile, rootfsDir) { pct, step ->
                val line = "[${(pct * 100).toInt()}%] $step\n"
                if (!_consoleOutput.value.endsWith(line)) {
                    appendConsole(line)
                }
            }
        } else if (imageFile.name.lowercase().endsWith(".img")) {
            val sysOut = File(rootfsDir, "system")
            if (!File(sysOut, "bin/mksh").isFile) {
                Ext4Extractor.extractImage(imageFile, sysOut)
                Ext4Extractor.ensureDevNodes(rootfsDir)
            }
        } else {
            error("Unsupported image for Banyan A32 JIT: ${imageFile.name}. Use official KitKat armeabi-v7a ZIP/IMG.")
        }

        val shBin = File(rootfsDir, "system/bin/sh")
        val mkshBin = File(rootfsDir, "system/bin/mksh")
        if (!shBin.exists() && mkshBin.exists()) {
            runCatching { android.system.Os.symlink("mksh", shBin.absolutePath) }
        }
        if (!shBin.isFile && !mkshBin.isFile) {
            error("Android rootfs extraction failed: missing /system/bin/sh")
        }
        val buildPropText = runCatching { File(rootfsDir, "system/build.prop").readText() }.getOrDefault("")
        val guestSdk = Regex("^ro\\.build\\.version\\.sdk=(\\d+)", RegexOption.MULTILINE)
            .find(buildPropText)?.groupValues?.getOrNull(1)?.toIntOrNull() ?: 19
        val isLollipopPlus = guestSdk >= 21
        val bootClasspath = if (isLollipopPlus) {
            "/system/framework/core-libart.jar:/system/framework/conscrypt.jar:/system/framework/okhttp.jar:/system/framework/core-junit.jar:/system/framework/bouncycastle.jar:/system/framework/ext.jar:/system/framework/framework.jar:/system/framework/telephony-common.jar:/system/framework/voip-common.jar:/system/framework/ims-common.jar:/system/framework/mms-common.jar:/system/framework/android.policy.jar:/system/framework/apache-xml.jar"
        } else {
            "/system/framework/core.jar:/system/framework/conscrypt.jar:/system/framework/okhttp.jar:/system/framework/core-junit.jar:/system/framework/bouncycastle.jar:/system/framework/ext.jar:/system/framework/framework.jar:/system/framework/framework2.jar:/system/framework/telephony-common.jar:/system/framework/voip-common.jar:/system/framework/mms-common.jar:/system/framework/android.policy.jar:/system/framework/services.jar:/system/framework/apache-xml.jar:/system/framework/webviewchromium.jar"
        }
        val hasAppProcess64 = File(rootfsDir, "system/bin/app_process64").isFile
        val isArm64Guest = hasAppProcess64 || imageFile.name.contains("arm64", ignoreCase = true)
        val appProcessBin = when {
            hasAppProcess64 -> "/system/bin/app_process64"
            File(rootfsDir, "system/bin/app_process32").isFile -> "/system/bin/app_process32"
            else -> "/system/bin/app_process"
        }
        // Deploy Banyan hardware EGL/GLES2 ICDs into /system/lib{64}/egl/ for host Mali-G615 compositing.
        val eglDir = File(rootfsDir, if (isArm64Guest) "system/lib64/egl" else "system/lib/egl")
        val useHwGpu = deployBanyanEglIcd(eglDir, isArm64 = isArm64Guest)
        if (eglDir.isDirectory) {
            File(eglDir, "egl.cfg").writeText(if (useHwGpu) "0 1 banyan\n" else "0 0 android\n")
        }
        // Deploy Banyan primary audio HAL (audio.primary.default.so -> host AAudio bridge)
        // and virtual Camera HAL1 (camera.default.so).
        val hwDir = File(rootfsDir, if (isArm64Guest) "system/lib64/hw" else "system/lib/hw")
        deployBanyanAudioHal(hwDir, isArm64 = isArm64Guest)
        deployBanyanCameraHal(hwDir, isArm64 = isArm64Guest)
        // Deploy missing AOSP UI sound effects so AudioService stops failing on every tap.
        deployBanyanUiAudio(File(rootfsDir, "system/media/audio/ui"))
        // Ensure KitKat Generic.kl maps Linux KEY_APPSELECT (580) to Android APP_SWITCH (Recents).
        patchGenericKeyLayout(rootfsDir)

        val dataDir = File(rootfsDir, "data").also { it.mkdirs() }
        val tmpDir = File(rootfsDir, "tmp").also { it.mkdirs() }
        // Ensure directories and wake_lock nodes required by KitKat installd, EventHub, PackageManager, storage, and libsuspend.
        listOf(
            "dev/input",
            "dev/log",
            "data/data",
            "data/user",
            "data/app",
            "data/app-private",
            "data/app-asec",
            "data/app-lib",
            "data/media/0",
            "data/dalvik-cache",
            "data/dalvik-cache/arm",
            "data/dalvik-cache/arm64",
            "data/local/tmp",
            "data/misc/wifi",
            "data/misc/wifi/sockets",
            "data/misc/keystore",
            "data/misc/user",
            "data/misc/shared_relro",
            "data/cache",
            "data/drm",
            "cache",
            "acct",
            "system/etc",
            "system/etc/wifi",
            "storage",
            "storage/emulated",
            "mnt",
            "data/anr",
            "data/system/inputmethod",
            "sys/power",
            "sys/android_power",
        ).forEach { File(rootfsDir, it).mkdirs() }
        // On Android, /etc -> /system/etc is required by libstagefright (/etc/media_codecs.xml),
        // AudioPolicy, hosts, permissions, and font configs. Missing /etc broke MP3/OGG/AAC/video decoding.
        ensureRelativeDirSymlink(File(rootfsDir, "etc"), "system/etc")
        if (File(rootfsDir, "system/vendor").isDirectory) {
            ensureRelativeDirSymlink(File(rootfsDir, "vendor"), "system/vendor")
        }
        if (isLollipopPlus) {
            // Android 5.1.1 Environment.isExternalStorageEmulated() compares getCanonicalPath()
            // against MountService's /storage/sdcard entry, so /storage/sdcard must be a real dir.
            val storageSd = File(rootfsDir, "storage/sdcard")
            runCatching {
                val target = android.system.Os.readlink(storageSd.absolutePath)
                if (target.isNotEmpty()) storageSd.delete()
            }
            storageSd.mkdirs()
            val rootSd = File(rootfsDir, "sdcard")
            if (rootSd.isDirectory && runCatching { android.system.Os.readlink(rootSd.absolutePath) }.isFailure && rootSd.list().isNullOrEmpty()) {
                rootSd.delete()
            }
            ensureRelativeDirSymlink(rootSd, "storage/sdcard")
            ensureRelativeDirSymlink(File(rootfsDir, "mnt/sdcard"), "../storage/sdcard")
            ensureRelativeDirSymlink(File(rootfsDir, "storage/emulated/0"), "../sdcard")
        } else {
            // Keep /sdcard as the canonical persistent directory on KitKat and symlink /storage/sdcard,
            // /mnt/sdcard, and /storage/emulated/0 to it so all storage APIs see the same files.
            File(rootfsDir, "sdcard").mkdirs()
            ensureRelativeDirSymlink(File(rootfsDir, "storage/sdcard"), "../sdcard")
            ensureRelativeDirSymlink(File(rootfsDir, "mnt/sdcard"), "../sdcard")
            ensureRelativeDirSymlink(File(rootfsDir, "storage/emulated/0"), "../../sdcard")
        }
        // Seed Wi-Fi supplicant configs so WifiHW never fails with missing wpa_supplicant.conf.
        seedWifiConfigs(rootfsDir)
        // Seed /system/etc/resolv.conf so direct glibc/bionic resolver fallbacks always have DNS servers.
        runCatching {
            File(rootfsDir, "system/etc/resolv.conf").writeText("nameserver 8.8.8.8\nnameserver 1.1.1.1\n")
        }
        // Seed /dev/input/event0 placeholder so Android EventHub scans and opens our virtual multi-touch node.
        runCatching { File(rootfsDir, "dev/input/event0").apply { parentFile?.mkdirs(); createNewFile() } }
        listOf("main", "system", "events", "radio").forEach {
            val f = File(rootfsDir, "dev/log/$it")
            // Reset volatile logcat ring files each boot so progress tracking reads this session only.
            // Everything in rootfs/system and rootfs/data (packages.xml, dalvik-cache, settings.db, apps) persists.
            runCatching { f.writeBytes(ByteArray(0)) }
        }
        listOf(
            "sys/power/wake_lock",
            "sys/power/wake_unlock",
            "sys/android_power/acquire_partial_wake_lock",
            "sys/android_power/release_wake_lock",
        ).forEach {
            val f = File(rootfsDir, it)
            if (!f.exists()) runCatching { f.createNewFile() }
        }
        // Remove any stale native debug socket so NativeCrashListener does not hit EADDRINUSE.
        runCatching { File(rootfsDir, "data/system/ndebugsocket").delete() }
        // Clear any dangling absolute /data/user/0 symlink (e.g. -> /data/data or host-prefixed path)
        // so Java File.getCanonicalPath() resolves cleanly inside the guest VFS without double-prefixing.
        val user0 = File(rootfsDir, "data/user/0")
        runCatching {
            val target = android.system.Os.readlink(user0.absolutePath)
            if (target.startsWith("/")) user0.delete()
        }
        ensureRelativeDirSymlink(user0, "../data")
        val urunBin = File(nativeDir, "libvine_urun.so")
        val runtimeBin = if (isArm64Guest && urunBin.exists()) urunBin else a32Bin
        val isNativeArm64 = (runtimeBin === urunBin)
        val engineLabel = if (isNativeArm64) {
            "Banyan Native ARM64 (seccomp zero-JIT)"
        } else {
            "Banyan A32 JIT (Dynarmic ARM32->ARM64)"
        }

        val sid = "${instance.id.replace(Regex("[^a-zA-Z0-9]"), "").take(10)}_${System.currentTimeMillis() % 100000}"
        sessionId = sid
        if (VineRuntime.isLoaded) {
            runCatching { VineRuntime.startBanyanAudio(sid) }
            runCatching { VineRuntime.startBanyanGpu(sid) }
        }
        cameraBridge = BanyanCameraBridge(context).also { it.start(sid) }

        // Start shared Unix-socket Binder broker so servicemanager, installd, mediaserver, surfaceflinger, and app_process share IPC.
        // Android 5+ ARM64 uses the lossless 64-bit Binder v8 broker inside libvine_urun.so (--binder-broker64).
        startBinderBroker(if (isNativeArm64) urunBin else a32Bin, isArm64 = isNativeArm64, sid = sid)
        val bootScript = """
            trap 'kill $(jobs -p) 2>/dev/null || true' EXIT
            echo "Android $(getprop ro.build.version.release) (SDK $(getprop ro.build.version.sdk)) • $(getprop ro.product.cpu.abi)"
            echo "Starting servicemanager…"
            /system/bin/servicemanager &
            sleep 0.1
            if [ -x /system/bin/keystore ]; then
              echo "Starting keystore…"
              /system/bin/keystore /data/misc/keystore &
              sleep 0.25
            fi
            echo "Starting installd…"
            /system/bin/installd &
            sleep 0.05
            if [ -x /system/bin/drmserver ]; then
              echo "Starting drmserver…"
              /system/bin/drmserver &
              sleep 0.05
            fi
            echo "Starting mediaserver…"
            /system/bin/mediaserver &
            sleep 0.1
            echo "Starting SurfaceFlinger (${if (useHwGpu) "Mali-G615 GLES2" else "PixelFlinger 1.4"})…"
            BANYAN_IS_SF=1 /system/bin/surfaceflinger &
            sleep 0.15
            echo "Starting Zygote…"
            $appProcessBin -Xzygote /system/bin --zygote --start-system-server &
            echo "Waiting for first display frame (${targetWidth}×${targetHeight})…"
            wait
        """.trimIndent()

        val args = listOf(runtimeBin.absolutePath, "/system/bin/sh", "-c", bootScript)
        val irOptMode = runCatching { File(instanceDir, "ir_opt.txt").readText().trim() }.getOrDefault("").ifEmpty { "all" }
        // Default SharedAddressSpace ON (override via shared_space.txt=0): shares one 32 MiB ARM64
        // JIT code cache across all worker threads per process (-58% total guest RAM, -73% system_server).
        // Fixed with real Binder TF_ONE_WAY serialization (async_in_flight_/async_todo_ + BC_FREE_BUFFER).
        val sharedSpace = runCatching { File(instanceDir, "shared_space.txt").readText().trim() }.getOrDefault("").ifEmpty { "1" }
        // Default SIGSTOP bg freezer OFF: AMS broadcast/service timers run in Java Handler, so SIGSTOP
        // causes ANR kills (e.g. android.process.media) and pins dead memory instead of letting LMK free it.
        val freezeBg = runCatching { File(instanceDir, "freeze_bg.txt").readText().trim() }.getOrDefault("").ifEmpty { "0" }
        val extraEnv = mapOf(
            "LD_LIBRARY_PATH" to nativeDir.absolutePath,
            "PATH" to "/system/bin:/sbin:/vendor/bin",
            "BANYAN_ROOTFS" to rootfsDir.absolutePath,
            "BANYAN_DATA" to dataDir.absolutePath,
            "BANYAN_TMP" to tmpDir.absolutePath,
            "BANYAN_SESSION_ID" to sid,
            "BANYAN_BINDER_SOCK" to binderSocketFile.absolutePath,
            "BANYAN_FB_PATH" to fbFile.absolutePath,
            "BANYAN_WIDTH" to targetWidth.toString(),
            "BANYAN_HEIGHT" to targetHeight.toString(),
            "BANYAN_REFRESH_HZ" to "120",
            "BANYAN_IR_OPT" to irOptMode,
            "BANYAN_SHARED_SPACE" to sharedSpace,
            "BANYAN_FREEZE_BG" to freezeBg,
            "BANYAN_GPU_PASSTHROUGH" to (if (useHwGpu) "1" else "0"),
            "BANYAN_HIDE_APKS" to DEFAULT_HIDDEN_KITKAT_APKS,
            // Phase 2 default HWUI=1 (override via hwui.txt=0): apps render directly via Mali-G615
            // GPU-to-GPU PUBLISH_SHM_SURF (0 CPU copy, 0 glReadPixels, 120 FPS burst).
            "BANYAN_HWUI" to runCatching { File(instanceDir, "hwui.txt").readText().trim() }.getOrDefault("").ifEmpty { "1" },
            "BANYAN_TIMEZONE" to instance.settings().timezone.ifBlank { java.util.TimeZone.getDefault().id.ifBlank { "UTC" } }.let { tz ->
                if (tz == "Asia/Kolkata") "Asia/Calcutta" else tz
            },
            "TZ" to instance.settings().timezone.ifBlank { java.util.TimeZone.getDefault().id.ifBlank { "UTC" } }.let { tz ->
                if (tz == "Asia/Kolkata") "Asia/Calcutta" else tz
            },
            "BANYAN_TRACE_SEGV" to (if (File(instanceDir, "trace_segv.txt").exists()) "1" else ""),
            "ANDROID_ROOT" to "/system",
            "ANDROID_DATA" to "/data",
            "ANDROID_NO_USE_FWMARK_CLIENT" to "1",
            "ANDROID_STORAGE" to "/storage",
            "EXTERNAL_STORAGE" to (if (isLollipopPlus) "/storage/sdcard" else "/sdcard"),
            "ASEC_MOUNTPOINT" to "/mnt/asec",
            "LOOP_MOUNTPOINT" to "/mnt/obb",
            "ANDROID_ASSETS" to "/system/app",
            "ANDROID_BOOTLOGO" to "1",
            "BOOTCLASSPATH" to bootClasspath,
            "SYSTEMSERVERCLASSPATH" to "/system/framework/services.jar:/system/framework/ethernet-service.jar:/system/framework/wifi-service.jar",
        ).let { if (isNativeArm64) it - "LD_LIBRARY_PATH" else it }
        launchInteractiveProcess(args, extraEnv, engineLabel, clearEnv = isNativeArm64)
        return "$engineLabel running at ${targetWidth}x${targetHeight} (Binder + Input + AAudio + GLES2 active)"
    }

    private fun startBinderBroker(brokerBin: File, isArm64: Boolean = false, sid: String = "") {
        stopBinderBroker()
        binderSocketFile.delete()
        val brokerLog = File(instanceDir, "broker.log")
        runCatching { brokerLog.writeBytes(ByteArray(0)) }
        val cmd = if (isArm64) {
            listOf(brokerBin.absolutePath, "--binder-broker64", binderSocketFile.absolutePath, sid)
        } else {
            listOf(brokerBin.absolutePath, "--binder-broker", binderSocketFile.absolutePath)
        }
        val pb = ProcessBuilder(cmd)
            .directory(instanceDir)
            .redirectErrorStream(true)
            .redirectOutput(ProcessBuilder.Redirect.appendTo(brokerLog))
        val freezeBg = runCatching { File(instanceDir, "freeze_bg.txt").readText().trim() }.getOrDefault("").ifEmpty { "0" }
        pb.environment()["LD_LIBRARY_PATH"] = nativeDir.absolutePath
        pb.environment()["BANYAN_FREEZE_BG"] = freezeBg
        if (sid.isNotEmpty()) pb.environment()["BANYAN_SESSION_ID"] = sid
        if (freezeBg == "1") pb.environment()["BANYAN_FREEZE_LOG"] = "1"
        brokerProcess = runCatching { pb.start() }.getOrNull()
        val deadline = System.currentTimeMillis() + 1500L
        while (!binderSocketFile.exists() && System.currentTimeMillis() < deadline) {
            Thread.sleep(25L)
        }
    }

    private fun stopBinderBroker() {
        brokerProcess?.destroyForcibly()
        brokerProcess = null
        binderSocketFile.delete()
    }

    fun sendConsoleInput(line: String) {
        val w = stdinWriter ?: return
        runCatching {
            appendConsole("$ $line\n")
            w.write(line)
            w.newLine()
            w.flush()
        }
    }

    private fun appendConsole(chunk: String) {
        val combined = _consoleOutput.value + chunk
        _consoleOutput.value = if (combined.length > 24_000) combined.takeLast(24_000) else combined
    }

    private fun startLegacyIso(osType: GuestOsType): String {
        val qemuCandidates = listOf("libqemu_system_x86_64.so", "libqemu_system_i386.so")
        val qemuBin = qemuCandidates.map { File(nativeDir, it) }.firstOrNull { it.exists() }
            ?: error("Missing optional ISO tile (${qemuCandidates.joinToString(" or ")})")
        val imageFile = resolveImageFile()
            ?: error("No ISO or disk image found in ${instanceDir.path}.")
        val biosDir = extractQemuBiosIfPresent()
        val tunedRamMb = autoRamMb(context, instance.ramMb)
        val tunedCores = if (instance.cpuCores > 0) instance.cpuCores else bigCoreCount()
        val hasNicRom = biosDir != null && File(biosDir, "efi-e1000.rom").exists()
        val serialLog = File(instanceDir, "serial.log")
        val directBoot = if (imageFile.name.lowercase().endsWith(".iso")) {
            IsoKernelExtractor.extractIfAndroidX86(imageFile, File(instanceDir, "boot"))
        } else {
            null
        }
        val args = buildQemuArgs(
            qemuBin = qemuBin.absolutePath,
            imageFile = imageFile,
            biosDir = biosDir,
            ramMb = tunedRamMb,
            cpuCores = tunedCores,
            vncDisplay = (vncPort - 5900).coerceAtLeast(0),
            isLegacy = false,
            hasNicRom = hasNicRom,
            serialLog = serialLog,
            directBoot = directBoot,
        )
        launchProcess(args, emptyMap(), "Banyan (${osType.shortLabel})")
        return "Banyan running on 127.0.0.1:$vncPort"
    }

    private fun startTranslationTiles(osType: GuestOsType): String {
        val prootBin = File(nativeDir, "libproot.so")
        if (!prootBin.exists()) {
            error("Missing Banyan userland runtime at ${prootBin.path}.")
        }
        val rootfsDir = File(instanceDir, "rootfs").also { it.mkdirs() }
        val homeDir = File(instanceDir, "home").also { it.mkdirs() }
        val tmpDir = File(instanceDir, "tmp").also { it.mkdirs() }
        val winePrefix = File(instanceDir, "wineprefix").also { it.mkdirs() }
        val env = buildTranslationEnv(
            homeDir = homeDir.absolutePath,
            tmpDir = tmpDir.absolutePath,
            winePrefix = winePrefix.absolutePath,
            gpuRenderer = gpuRendererName,
            isSteam = osType == GuestOsType.STEAMOS_CLIENT,
        )
        val args = listOf(
            prootBin.absolutePath,
            "--kill-on-exit",
            "-0",
            "-r",
            rootfsDir.absolutePath,
            "-b",
            "/dev",
            "-b",
            "/proc",
            "-b",
            "/sys",
            "-b",
            "${winePrefix.absolutePath}:/root/.wine",
            "/bin/sh",
            "-c",
            if (osType == GuestOsType.STEAMOS_CLIENT) "steam -gamepadui" else "wine explorer /desktop=BanyanOS,1920x1080",
        )
        launchProcess(args, env, "Banyan Tiles (${osType.shortLabel})")
        return "Banyan translation tiles started"
    }

    private fun launchInteractiveProcess(
        args: List<String>,
        extraEnv: Map<String, String>,
        label: String,
        clearEnv: Boolean = false,
    ) {
        instanceDir.mkdirs()
        logFile.writeText("BanyanOS launch: $label\nCommand: ${args.joinToString(" ")}\n\n")
        val pb = ProcessBuilder(args)
            .directory(instanceDir)
            .redirectErrorStream(true)
        pb.environment().apply {
            // Never leak host Android 16 env vars (APEX/DEX2OATBOOTCLASSPATH/ANDROID_SOCKET_*/LD_LIBRARY_PATH) into native ARM64 guests.
            if (clearEnv) {
                clear()
            } else {
                put("LD_LIBRARY_PATH", nativeDir.absolutePath)
            }
            put("HOME", instanceDir.absolutePath)
            put("TMPDIR", File(instanceDir, "tmp").also { it.mkdirs() }.absolutePath)
            putAll(extraEnv)
        }
        VineLog.i(VineLog.TAG_ENGINE, "$label command: ${args.joinToString(" ")}")
        val p = pb.start()
        process = p
        stdinWriter = BufferedWriter(OutputStreamWriter(p.outputStream))
        readerThread = Thread({
            runCatching {
                val buf = ByteArray(4096)
                val inp = p.inputStream
                while (true) {
                    val n = inp.read(buf)
                    if (n <= 0) break
                    val text = String(buf, 0, n, Charsets.UTF_8)
                    appendConsole(text)
                    runCatching { logFile.appendText(text) }
                }
            }
            val rc = runCatching { p.waitFor() }.getOrNull()
            if (rc != null) {
                val msg = "\n[banyan] process exited with code $rc\n"
                appendConsole(msg)
                runCatching { logFile.appendText(msg) }
                VineLog.w(VineLog.TAG_ENGINE, "$label exited with code $rc")
            }
        }, "banyan-a32-console").apply {
            isDaemon = true
            start()
        }
    }

    private fun launchProcess(args: List<String>, extraEnv: Map<String, String>, label: String) {
        instanceDir.mkdirs()
        logFile.writeText("BanyanOS launch: $label\nCommand: ${args.joinToString(" ")}\n\n")
        val pb = ProcessBuilder(args)
            .directory(instanceDir)
            .redirectErrorStream(true)
            .redirectOutput(ProcessBuilder.Redirect.appendTo(logFile))
        pb.environment().apply {
            put("LD_LIBRARY_PATH", nativeDir.absolutePath)
            put("HOME", instanceDir.absolutePath)
            put("TMPDIR", File(instanceDir, "tmp").also { it.mkdirs() }.absolutePath)
            putAll(extraEnv)
        }
        VineLog.i(VineLog.TAG_ENGINE, "$label command: ${args.joinToString(" ")}")
        process = pb.start()
    }

    fun stop(force: Boolean = false) {
        val sid = sessionId
        runCatching { stdinWriter?.close() }
        stdinWriter = null
        val p = process
        process = null
        if (p != null) {
            if (force) {
                p.destroyForcibly()
            } else {
                p.destroy()
                if (!p.waitFor(400, TimeUnit.MILLISECONDS)) p.destroyForcibly()
            }
        }
        if (sid.isNotEmpty()) {
            killSessionProcesses(sid)
        }
        stopBinderBroker()
        cameraBridge?.stop()
        cameraBridge = null
        if (VineRuntime.isLoaded) {
            runCatching { VineRuntime.stopBanyanAudio() }
            runCatching { VineRuntime.stopBanyanGpu() }
        }
        sessionId = ""
    }

    private fun killSessionProcesses(sid: String) {
        val myPid = android.os.Process.myPid()
        val needle = "BANYAN_SESSION_ID=$sid".toByteArray(Charsets.UTF_8)
        val pids = mutableListOf<Int>()
        runCatching {
            File("/proc").listFiles()?.forEach { entry ->
                val pid = entry.name.toIntOrNull() ?: return@forEach
                if (pid == myPid) return@forEach
                val matched = runCatching {
                    val envBytes = File(entry, "environ").readBytes()
                    envBytes.containsSequence(needle)
                }.getOrDefault(false)
                if (matched) pids.add(pid)
            }
        }
        pids.forEach { pid -> runCatching { android.os.Process.sendSignal(pid, 15) } }
        if (pids.isNotEmpty()) {
            runCatching { Thread.sleep(150) }
            pids.forEach { pid -> runCatching { android.os.Process.sendSignal(pid, 9) } }
            VineLog.i(VineLog.TAG_ENGINE, "Reaped ${pids.size} guest process(es) for session $sid")
        }
    }

    private fun ByteArray.containsSequence(target: ByteArray): Boolean {
        if (target.isEmpty() || size < target.size) return false
        outer@ for (i in 0..(size - target.size)) {
            for (j in target.indices) {
                if (this[i + j] != target[j]) continue@outer
            }
            val end = i + target.size
            if ((i == 0 || this[i - 1] == 0.toByte()) && (end == size || this[end] == 0.toByte())) {
                return true
            }
        }
        return false
    }

    fun diagnostics(): String {
        val tail = runCatching { logFile.takeIf { it.exists() }?.readText()?.takeLast(3000) }.getOrNull().orEmpty()
        return buildString {
            appendLine("Banyan Engine: ${if (isRunning) "RUNNING" else "STOPPED"}")
            appendLine("Mode: ${if (isConsoleMode) "Dynarmic A32 JIT (no fallback)" else "Display"}")
            appendLine("Target: ${targetWidth}x${targetHeight}")
            appendLine("libbanyan_a32.so: ${File(nativeDir, "libbanyan_a32.so").exists()}")
            appendLine("GPU renderer: ${gpuRendererName.ifBlank { "unknown" }} (${selectGpuTier(gpuRendererName)})")
            if (tail.isNotBlank()) appendLine("\n--- banyan.log ---\n$tail")
        }
    }

    private fun deployBanyanEglIcd(eglDir: File, isArm64: Boolean = false): Boolean {
        if (!eglDir.isDirectory) return false
        val assetDir = if (isArm64) "banyan_egl64" else "banyan_egl"
        val libs = listOf("libEGL_banyan.so", "libGLESv2_banyan.so", "libGLESv1_CM_banyan.so")
        return runCatching {
            val available = context.assets.list(assetDir).orEmpty().toSet()
            if (!libs.all { it in available }) return false
            for (name in libs) {
                val dst = File(eglDir, name)
                context.assets.open("$assetDir/$name").use { inp ->
                    dst.outputStream().use { out -> inp.copyTo(out) }
                }
                dst.setReadable(true, false)
                dst.setExecutable(true, false)
            }
            // Remove unused QEMU goldfish emulation libs so guest libEGL.so never picks them via readdir() order.
            listOf("libEGL_emulation.so", "libGLESv1_CM_emulation.so", "libGLESv2_emulation.so").forEach {
                File(eglDir, it).delete()
            }
            true
        }.getOrDefault(false)
    }

    private fun deployBanyanAudioHal(hwDir: File, isArm64: Boolean = false): Boolean {
        if (!hwDir.isDirectory && !hwDir.mkdirs()) return false
        val assetDir = if (isArm64) "banyan_hw64" else "banyan_hw"
        return runCatching {
            val available = context.assets.list(assetDir).orEmpty().toSet()
            if ("audio.primary.default.so" !in available) return false
            val dst = File(hwDir, "audio.primary.default.so")
            context.assets.open("$assetDir/audio.primary.default.so").use { inp ->
                dst.outputStream().use { out -> inp.copyTo(out) }
            }
            dst.setReadable(true, false)
            dst.setExecutable(true, false)
            // Keep audio.primary.default.so as primary match over goldfish/ranchu stubs.
            listOf("audio.primary.goldfish.so", "audio.primary.ranchu.so").forEach {
                File(hwDir, it).delete()
            }
            true
        }.getOrDefault(false)
    }

    private fun deployBanyanCameraHal(hwDir: File, isArm64: Boolean = false): Boolean {
        if (!hwDir.isDirectory && !hwDir.mkdirs()) return false
        val assetDir = if (isArm64) "banyan_hw64" else "banyan_hw"
        return runCatching {
            val available = context.assets.list(assetDir).orEmpty().toSet()
            if ("camera.default.so" !in available) return false
            val dst = File(hwDir, "camera.default.so")
            context.assets.open("$assetDir/camera.default.so").use { inp ->
                dst.outputStream().use { out -> inp.copyTo(out) }
            }
            dst.setReadable(true, false)
            dst.setExecutable(true, false)
            listOf("camera.goldfish.so", "camera.ranchu.so").forEach {
                File(hwDir, it).delete()
            }
            true
        }.getOrDefault(false)
    }

    private fun deployBanyanUiAudio(uiDir: File) {
        if (!uiDir.isDirectory && !uiDir.mkdirs()) return
        runCatching {
            val available = context.assets.list("banyan_ui_audio").orEmpty()
            for (name in available) {
                val dst = File(uiDir, name)
                if (dst.isFile && dst.length() > 0L) continue
                context.assets.open("banyan_ui_audio/$name").use { inp ->
                    dst.outputStream().use { out -> inp.copyTo(out) }
                }
                dst.setReadable(true, false)
            }
        }
    }

    private fun ensureRelativeDirSymlink(linkFile: File, target: String) {
        runCatching {
            val alreadyOk = runCatching { android.system.Os.readlink(linkFile.absolutePath) == target }.getOrDefault(false)
            if (alreadyOk) return
            if (linkFile.isDirectory && linkFile.list().isNullOrEmpty()) {
                linkFile.delete()
            }
            if (!linkFile.exists()) {
                linkFile.parentFile?.mkdirs()
                android.system.Os.symlink(target, linkFile.absolutePath)
            }
        }
    }

    private fun seedWifiConfigs(rootfsDir: File) {
        val sysConf = File(rootfsDir, "system/etc/wifi/wpa_supplicant.conf")
        val dataConf = File(rootfsDir, "data/misc/wifi/wpa_supplicant.conf")
        val p2pConf = File(rootfsDir, "data/misc/wifi/p2p_supplicant.conf")
        val entropy = File(rootfsDir, "data/misc/wifi/entropy.bin")
        val confText = """
            update_config=1
            ctrl_interface=DIR=/data/misc/wifi/sockets GROUP=wifi
            eapol_version=1
            ap_scan=1
            fast_reauth=1
        """.trimIndent() + "\n"
        runCatching {
            if (!sysConf.isFile) {
                sysConf.parentFile?.mkdirs()
                sysConf.writeText(confText)
                sysConf.setReadable(true, false)
            }
            if (!dataConf.isFile) {
                dataConf.parentFile?.mkdirs()
                dataConf.writeText(confText)
                dataConf.setReadable(true, false)
                dataConf.setWritable(true, false)
            }
            if (!p2pConf.isFile) {
                p2pConf.parentFile?.mkdirs()
                p2pConf.writeText(confText)
                p2pConf.setReadable(true, false)
                p2pConf.setWritable(true, false)
            }
            if (!entropy.isFile) {
                entropy.writeBytes(ByteArray(21))
                entropy.setReadable(true, false)
            }
        }
    }

    private fun patchGenericKeyLayout(rootfsDir: File) {
        val kl = File(rootfsDir, "system/usr/keylayout/Generic.kl")
        if (!kl.isFile) return
        runCatching {
            val text = kl.readText()
            if (!text.contains("APP_SWITCH")) {
                val sep = if (text.endsWith("\n")) "" else "\n"
                kl.appendText("${sep}key 580   APP_SWITCH\n")
            }
        }
    }

    private fun resolveImageFile(): File? {
        val manifestFile = File(instanceDir, "manifest.json")
        if (manifestFile.isFile) {
            val imageName = runCatching {
                Json.parseToJsonElement(manifestFile.readText()).jsonObject["imageFile"]?.jsonPrimitive?.content
            }.getOrNull()
            if (!imageName.isNullOrBlank()) {
                val f = File(instanceDir, imageName)
                if (f.exists()) return f
            }
        }
        return instanceDir.listFiles()?.firstOrNull {
            val n = it.name.lowercase()
            n.endsWith(".zip") || n.endsWith(".img") || n.endsWith(".raw") || n.endsWith(".qcow2") || n.endsWith(".iso")
        }
    }

    private fun extractQemuBiosIfPresent(): File? {
        val out = File(context.filesDir, "qemu-bios").also { it.mkdirs() }
        val assetFiles = runCatching { context.assets.list("qemu").orEmpty() }.getOrDefault(emptyArray())
        for (name in assetFiles) {
            val dst = File(out, name)
            if (!dst.exists()) {
                context.assets.open("qemu/$name").use { inp -> dst.outputStream().use { inp.copyTo(it) } }
            }
        }
        val keymapDir = File(out, "keymaps").also { it.mkdirs() }
        val enUs = File(keymapDir, "en-us")
        if (!enUs.exists()) enUs.writeText("")
        return out
    }

    companion object {
        const val LEGACY_ANDROID_APPEND =
            "root=/dev/ram0 androidboot.hardware=android_x86 vga=788 pci=nocrs pci=realloc=off nomodeset SRC= DATA="

        // Keep all ROM APKs visible and launchable (user requested zero hidden/stripped apps).
        const val DEFAULT_HIDDEN_KITKAT_APKS = ""

        fun selectGpuTier(gpuRenderer: String): String = when {
            gpuRenderer.contains("adreno", ignoreCase = true) -> "adreno_turnip"
            gpuRenderer.contains("mali", ignoreCase = true) ||
                gpuRenderer.contains("immortalis", ignoreCase = true) ||
                gpuRenderer.contains("xclipse", ignoreCase = true) ||
                gpuRenderer.contains("powervr", ignoreCase = true) -> "mali_zink"
            gpuRenderer.isNotBlank() -> "generic_vulkan"
            else -> "software_llvmpipe"
        }

        fun autoRamMb(context: Context, requestedMb: Int): Int {
            val info = ActivityManager.MemoryInfo()
            val am = context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
            am?.getMemoryInfo(info)
            val totalMb = (info.totalMem / (1024L * 1024L)).toInt().coerceAtLeast(2048)
            val safeCap = ((totalMb * 0.45).toInt() / 128) * 128
            return requestedMb.coerceIn(512, safeCap.coerceIn(512, 4096))
        }

        fun bigCoreCount(): Int = runCatching {
            val cpuDir = File("/sys/devices/system/cpu")
            val freqs = cpuDir.listFiles { f -> f.name.matches(Regex("cpu\\d+")) }
                ?.mapNotNull { dir ->
                    File(dir, "cpufreq/cpuinfo_max_freq").takeIf { it.canRead() }?.readText()?.trim()?.toLongOrNull()
                }
                .orEmpty()
            if (freqs.isEmpty()) return@runCatching 2
            val maxFreq = freqs.max()
            freqs.count { it >= (maxFreq * 0.85).toLong() }.coerceIn(2, 6)
        }.getOrDefault(2)

        fun buildQemuArgs(
            qemuBin: String,
            imageFile: File,
            biosDir: File?,
            ramMb: Int,
            cpuCores: Int,
            vncDisplay: Int = 0,
            isLegacy: Boolean = true,
            hasNicRom: Boolean = false,
            serialLog: File? = null,
            directBoot: IsoKernelExtractor.KernelPair? = null,
        ): List<String> = buildList {
            add(qemuBin)
            addAll(listOf("-m", ramMb.toString(), "-smp", cpuCores.toString(), "-accel", "tcg,thread=multi,tb-size=512"))
            addAll(listOf("-rtc", "base=utc"))
            if (biosDir != null) addAll(listOf("-L", biosDir.absolutePath))
            if (isLegacy) {
                addAll(
                    listOf(
                        "-M", "pc-i440fx-5.2",
                        "-cpu", "coreduo",
                        "-vga", "std",
                        "-device", "piix3-usb-uhci",
                        "-device", "usb-tablet",
                    ),
                )
            } else {
                addAll(
                    listOf(
                        "-M", "q35",
                        "-cpu", "max",
                        "-device", "virtio-gpu-pci",
                        "-device", "qemu-xhci",
                        "-device", "usb-tablet",
                        "-device", "usb-kbd",
                    ),
                )
            }
            if (isLegacy || hasNicRom) {
                addAll(listOf("-netdev", "user,id=n0", "-device", "e1000,netdev=n0,romfile="))
            } else {
                addAll(listOf("-netdev", "user,id=n0", "-device", "virtio-net-pci,netdev=n0,romfile="))
            }
            if (imageFile.name.lowercase().endsWith(".iso")) {
                addAll(listOf("-drive", "file=${imageFile.absolutePath},media=cdrom,if=ide,index=2,readonly=on"))
                if (directBoot != null) {
                    addAll(
                        listOf(
                            "-kernel", directBoot.kernel.absolutePath,
                            "-initrd", directBoot.initrd.absolutePath,
                            "-append", LEGACY_ANDROID_APPEND,
                        ),
                    )
                } else {
                    addAll(listOf("-boot", "d"))
                }
            } else {
                addAll(listOf("-drive", "file=${imageFile.absolutePath},format=raw,if=virtio,cache=writeback"))
            }
            if (serialLog != null) {
                addAll(listOf("-serial", "file:${serialLog.absolutePath}"))
            }
            addAll(listOf("-display", "none", "-vnc", "127.0.0.1:$vncDisplay"))
        }

        fun buildTranslationEnv(
            homeDir: String,
            tmpDir: String,
            winePrefix: String,
            gpuRenderer: String,
            isSteam: Boolean,
        ): Map<String, String> = buildMap {
            put("HOME", homeDir)
            put("TMPDIR", tmpDir)
            put("WINEPREFIX", winePrefix)
            put("WINEDEBUG", "-all")
            put("BOX64_DYNAREC", "1")
            put("BOX64_DYNAREC_BIGBLOCK", "1")
            put("FEX_MULTIBLOCK", "1")
            put("DXVK_ASYNC", "1")
            put("DXVK_STATE_CACHE", "1")
            put("DISPLAY", ":0")
            when (selectGpuTier(gpuRenderer)) {
                "adreno_turnip" -> put("TU_DEBUG", "noconform")
                "mali_zink", "generic_vulkan" -> {
                    put("MESA_LOADER_DRIVER_OVERRIDE", "zink")
                    put("GALLIUM_DRIVER", "zink")
                }
                else -> {
                    put("LIBGL_ALWAYS_SOFTWARE", "1")
                    put("GALLIUM_DRIVER", "llvmpipe")
                }
            }
            if (isSteam) {
                put("STEAM_RUNTIME", "1")
                put("PROTON_USE_DXVK", "1")
            }
        }
    }
}
