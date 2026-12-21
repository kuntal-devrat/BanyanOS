package com.hexadecinull.vineos.ui.viewmodel

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Rect
import android.net.Uri
import android.os.SystemClock
import android.provider.OpenableColumns
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import java.io.File
import java.io.RandomAccessFile
import java.nio.channels.FileChannel
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.NavButtonsMode
import com.hexadecinull.vineos.data.models.ScreenFit
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.data.models.VMStatus
import com.hexadecinull.vineos.data.models.settings
import com.hexadecinull.vineos.data.repository.AppPreferences
import com.hexadecinull.vineos.data.repository.InstanceRepository
import com.hexadecinull.vineos.domain.DisplayStats
import com.hexadecinull.vineos.domain.DisplayStatsMeter
import com.hexadecinull.vineos.domain.Presenter
import com.hexadecinull.vineos.domain.VineVMManager
import com.hexadecinull.vineos.engine.banyan.VncClient
import com.hexadecinull.vineos.helper.TouchPoint
import com.hexadecinull.vineos.native.VineRuntime
import com.hexadecinull.vineos.util.GpuSupport
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.lifecycle.HiltViewModel
import dagger.hilt.android.qualifiers.ApplicationContext
import javax.inject.Inject
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

/** Everything behind the VM screen: framebuffer wait, Surface hand over, touch and key forwarding, presenter logging. */
@HiltViewModel
class VMDisplayViewModel @Inject constructor(
    @ApplicationContext private val context: Context,
    private val vmManager: VineVMManager,
    private val instanceRepo: InstanceRepository,
    private val prefs: AppPreferences,
) : ViewModel() {

    private val appSettings: StateFlow<AppSettings> = prefs.settings.stateIn(viewModelScope, SharingStarted.Eagerly, AppSettings())

    val navButtons: StateFlow<NavButtonsMode> = prefs.navButtons.stateIn(viewModelScope, SharingStarted.Eagerly, NavButtonsMode.HIDDEN)
    val screenFit: StateFlow<ScreenFit> = prefs.screenFit.stateIn(viewModelScope, SharingStarted.Eagerly, ScreenFit.FILL)
    val avoidCutout: StateFlow<Boolean> = prefs.avoidCutout.stateIn(viewModelScope, SharingStarted.Eagerly, false)

    var instanceName by mutableStateOf("")
        private set
    var status by mutableStateOf(VMStatus.STOPPED)
        private set
    var errorText by mutableStateOf<String?>(null)
        private set

    var guestWidth by mutableIntStateOf(0)
        private set
    var guestHeight by mutableIntStateOf(0)
        private set
    var hasFrame by mutableStateOf(false)
        private set
    var stats by mutableStateOf<DisplayStats?>(null)
        private set
    var vncFrame by mutableStateOf<ImageBitmap?>(null)
        private set
    var isVncMode by mutableStateOf(false)
        private set
    var isConsoleMode by mutableStateOf(false)
        private set
    var consoleText by mutableStateOf("")
        private set
    var hasFbPixels by mutableStateOf(false)
        private set
    var bootProgress by mutableStateOf(0.05f)
        private set
    var bootStage by mutableStateOf("Starting Banyan Engine…")
        private set
    var bootError by mutableStateOf<String?>(null)
        private set
    var fileBrowserPath by mutableStateOf("")
        private set
    var fileBrowserEntries by mutableStateOf<List<GuestFileEntry>>(emptyList())
        private set
    var fileBrowserMessage by mutableStateOf<String?>(null)
        private set
    var fileBrowserBusy by mutableStateOf(false)
        private set

    val isActive: Boolean get() = status == VMStatus.BOOTING || status == VMStatus.RUNNING || status == VMStatus.PAUSED

    private var instance: VMInstance? = null
    private var displayHandle = 0L
    private var vncClient: VncClient? = null
    private var lastPresenter = PRESENTER_UNKNOWN
    private val meter = DisplayStatsMeter()
    private val keyMutex = Mutex()
    private var surface: Surface? = null
    private val lock = Any()
    private var jobs = emptyList<Job>()
    // Single-thread executor for ordered VNC pointer delivery — no coroutine-per-event allocation,
    // no experimental API needed.
    private val vncPointerExecutor = java.util.concurrent.Executors.newSingleThreadExecutor()
    private val vncPointerCtx = vncPointerExecutor.asCoroutineDispatcher()

    fun attach(id: String) {
        detach()
        val statusJob = viewModelScope.launch {
            vmManager.statusFlow(id).collect { status = it }
        }
        val errorJob = viewModelScope.launch {
            vmManager.errorFlow(id).collect { errorText = it }
        }
        val alreadyBooted = vmManager.isSessionBooted(id)
        if (alreadyBooted) {
            isConsoleMode = vmManager.isConsoleSession(id)
            guestWidth = vmManager.sessionWidth(id)
            guestHeight = vmManager.sessionHeight(id)
            bootProgress = 1.0f
            bootStage = "Display active (${guestWidth}×${guestHeight})"
            bootError = null
            hasFrame = true
            hasFbPixels = true
        }
        val displayJob = viewModelScope.launch(Dispatchers.Default) {
            val found = instanceRepo.getById(id) ?: return@launch
            instance = found
            instanceName = found.name
            displayLoop(found)
        }
        jobs = listOf(statusJob, errorJob, displayJob)
    }

    fun detach() {
        jobs.forEach { it.cancel() }
        jobs = emptyList()
        closeDisplay()
        runCatching { vncClient?.close() }
        vncClient = null
        vncFrame = null
        isVncMode = false
        isConsoleMode = false
        consoleText = ""
        hasFbPixels = false
        bootProgress = 0.05f
        bootStage = "Starting Banyan Engine…"
        bootError = null
        instance = null
        hasFrame = false
        stats = null
        meter.reset()
    }

    private suspend fun displayLoop(found: VMInstance) {
        while (true) {
            if (vmManager.isConsoleSession(found.id)) {
                isConsoleMode = true
                isVncMode = false
                guestWidth = vmManager.sessionWidth(found.id)
                guestHeight = vmManager.sessionHeight(found.id)
                hasFrame = true
                val fbJob = viewModelScope.launch(Dispatchers.IO) {
                    runFbSurfaceLoop(found.id)
                }
                val flow = vmManager.sessionConsoleOutput(found.id)
                try {
                    if (flow != null) {
                        flow.collect { consoleText = it }
                    }
                } finally {
                    fbJob.cancel()
                }
                delay(OPEN_RETRY_MS)
                continue
            }
            if (vmManager.isRootless(found.id)) {
                // Wait briefly while BanyanSession starts (it sets isConsoleMode before launching).
                if (status == VMStatus.BOOTING) {
                    delay(150L)
                    continue
                }
                val osType = com.hexadecinull.vineos.data.models.GuestOsType.fromId(found.settings().osType)
                if (osType == com.hexadecinull.vineos.data.models.GuestOsType.ANDROID_LEGACY ||
                    osType == com.hexadecinull.vineos.data.models.GuestOsType.ANDROID
                ) {
                    isConsoleMode = true
                    isVncMode = false
                    guestWidth = vmManager.sessionWidth(found.id)
                    guestHeight = vmManager.sessionHeight(found.id)
                    hasFrame = true
                    delay(OPEN_RETRY_MS)
                    continue
                }
                isVncMode = true
                runVncLoop()
                return
            }
            val handle = synchronized(lock) { displayHandle }
            if (handle == 0L) {
                if (isActive && VineRuntime.isLoaded) openDisplay(found, prefs.debugSettings.first().forcePresenter)
            } else {
                val info = VineRuntime.displayInfo(handle)
                hasFrame = info.size > 4 && info[4] > 0
                updateStats(info)
                if (info.size > 3 && info[2] > 0) {
                    guestWidth = info[2].toInt()
                    guestHeight = info[3].toInt()
                }
                logPresenterChange(handle, info)
                if (!isActive) closeDisplay()
            }
            delay(if (handle == 0L) OPEN_RETRY_MS else INFO_POLL_MS)
        }
    }

    private fun updateStats(info: LongArray) {
        if (appSettings.value.showDisplayStats) {
            stats = meter.update(info, SystemClock.elapsedRealtime())
        } else if (stats != null) {
            stats = null
            meter.reset()
        }
    }

    private fun openDisplay(found: VMInstance, forcedPresenter: Int) {
        val handle = VineRuntime.openDisplay(vmManager.vinefbPath(found))
        if (handle == 0L) return
        val settings = found.settings()
        VineRuntime.setFrameRateLimit(handle, settings.effectiveFpsCap(appSettings.value.defaultFpsCap))
        val gpu = GpuSupport.detect(context)
        val chosen = settings.gpuBackend(appSettings.value.defaultGpu).presenter(gpu.vulkanUsable)
        VineRuntime.setDisplayBackend(handle, if (forcedPresenter in Presenter.entries.map { it.code }) forcedPresenter else chosen)
        lastPresenter = PRESENTER_UNKNOWN
        synchronized(lock) {
            displayHandle = handle
            surface?.let {
                VineRuntime.attachSurface(handle, it)
                VineRuntime.startRendering(handle)
            }
        }
    }

    // info[6] is the presenter in use, -1 while none is attached. Logs when it changes, including a fallback and its reason.
    private fun logPresenterChange(handle: Long, info: LongArray) {
        val active = if (info.size > 6) info[6].toInt() else PRESENTER_NONE
        if (active == lastPresenter || active == PRESENTER_NONE) return
        lastPresenter = active
        VineLog.i(VineLog.TAG_ENGINE, "Display: ${VineRuntime.displayNote(handle)}")
    }

    private fun closeDisplay() {
        synchronized(lock) {
            val handle = displayHandle
            if (handle != 0L) {
                VineRuntime.stopRendering(handle)
                VineRuntime.detachSurface(handle)
                VineRuntime.closeDisplay(handle)
                displayHandle = 0L
            }
        }
        hasFrame = false
    }

    /** Gives the native bridge the new window and starts rendering. */
    fun onSurfaceReady(newSurface: Surface) {
        synchronized(lock) {
            surface = newSurface
            if (displayHandle != 0L) {
                VineRuntime.attachSurface(displayHandle, newSurface)
                VineRuntime.startRendering(displayHandle)
            }
            if (VineRuntime.isLoaded) {
                runCatching { VineRuntime.attachBanyanGpuSurface(newSurface) }
            }
        }
    }

    /** Stops rendering before the window is released, a Surface must not be touched after this callback returns. */
    fun onSurfaceDestroyed() {
        synchronized(lock) {
            if (displayHandle != 0L) {
                VineRuntime.stopRendering(displayHandle)
                VineRuntime.detachSurface(displayHandle)
            }
            if (VineRuntime.isLoaded) {
                runCatching { VineRuntime.attachBanyanGpuSurface(null) }
            }
            surface = null
        }
    }

    /** Forwards a gesture to the guest. Move events can be dropped under load, down and up events are always delivered. */
    fun onTouch(action: Int, actionIndex: Int, points: List<TouchPoint>) {
        val id = instance?.id ?: return
        val sid = vmManager.sessionId(id)
        if (!sid.isNullOrEmpty() && VineRuntime.isLoaded) {
            // Send directly on the cached non-blocking AF_UNIX DGRAM socket (~3 us) so touch events
            // stay strictly in FIFO order without spawning 120 coroutines/sec on Dispatchers.IO.
            val isUp = action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL
            for (pt in points) {
                val px = (pt.x * guestWidth).toInt().coerceIn(0, (guestWidth - 1).coerceAtLeast(0))
                val py = if (isUp) -1 else (pt.y * guestHeight).toInt().coerceIn(0, (guestHeight - 1).coerceAtLeast(0))
                runCatching { VineRuntime.sendBanyanTouch(sid, pt.id.coerceIn(0, 9), px, py) }
            }
        }
        vmManager.sendTouch(id, action, actionIndex, points)
    }

    private suspend fun runVncLoop() {
        // Two bitmaps for double-buffering — no allocation in the render loop
        var front: Bitmap? = null
        var back: Bitmap? = null
        while (true) {
            val client = VncClient("127.0.0.1", 5900)
            try {
                client.connect(timeoutMs = 3_000)
                vncClient = client
                guestWidth = client.width
                guestHeight = client.height
                val w = client.width.coerceAtLeast(1)
                val h = client.height.coerceAtLeast(1)
                // Pre-allocate both buffers; reuse across frames
                val curFront = front
                if (curFront == null || curFront.width != w || curFront.height != h) {
                    front = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
                    back  = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
                }
                VineLog.i(VineLog.TAG_ENGINE, "VNC connected: ${client.width}x${client.height} (${client.desktopName})")
                client.requestUpdate(incremental = false)
                while (true) {
                    val backBuf = back ?: break
                    val (updated, nextBitmap) = client.readMessage(backBuf)
                    val resized = nextBitmap !== backBuf
                    if (resized) {
                        // Server sent DesktopSize — reallocate both buffers
                        guestWidth = client.width
                        guestHeight = client.height
                        val nw = client.width.coerceAtLeast(1)
                        val nh = client.height.coerceAtLeast(1)
                        back  = Bitmap.createBitmap(nw, nh, Bitmap.Config.ARGB_8888)
                        front = Bitmap.createBitmap(nw, nh, Bitmap.Config.ARGB_8888)
                        client.requestUpdate(incremental = false)
                    } else if (updated) {
                        // Swap front/back — zero allocation
                        val tmp = front
                        front = backBuf
                        back = tmp
                        // Expose the new front without copying
                        vncFrame = front.asImageBitmap()
                        hasFrame = true
                        client.requestUpdate(incremental = true)
                    }
                }
            } catch (e: kotlinx.coroutines.CancellationException) {
                client.close()
                throw e
            } catch (e: Exception) {
                VineLog.w(VineLog.TAG_ENGINE, "VNC reconnect: ${e.message}")
                client.close()
                if (vncClient === client) vncClient = null
                delay(OPEN_RETRY_MS)
            }
        }
    }

    fun onVncPointer(normX: Float, normY: Float, pressed: Boolean) {
        val client = vncClient ?: return
        val x = (normX * client.width).toInt()
        val y = (normY * client.height).toInt()
        viewModelScope.launch(vncPointerCtx) {
            runCatching { client.sendPointer(x, y, if (pressed) 1 else 0) }
        }
    }

    fun onVncKey(keysym: Int, xtCode: Int = 0) {
        val client = vncClient ?: return
        viewModelScope.launch(Dispatchers.IO) {
            runCatching {
                if (xtCode != 0) {
                    client.sendXtKey(keysym, xtCode, true)
                    delay(40L)
                    client.sendXtKey(keysym, xtCode, false)
                } else {
                    client.sendKey(keysym, true)
                    delay(40L)
                    client.sendKey(keysym, false)
                }
            }
        }
    }

    private suspend fun runFbSurfaceLoop(instanceId: String) {
        val fbW = vmManager.sessionWidth(instanceId)
        val fbH = vmManager.sessionHeight(instanceId)
        val expectedBytes = fbW.toLong() * fbH.toLong() * 4L
        // Keep the bitmap and mapped buffer alive across iterations — no per-frame allocation
        var bitmap: Bitmap? = null
        var lastMappedPath = ""
        var mappedBuf: java.nio.MappedByteBuffer? = null
        var mappedRaf: java.io.RandomAccessFile? = null
        var lastLogPoll = 0L
        val bootStartMs = android.os.SystemClock.elapsedRealtime()
        try {
            while (true) {
                val now = android.os.SystemClock.elapsedRealtime()
                val path = vmManager.sessionFbPath(instanceId)
                val fbFile = path?.let { File(it) }
                if (!hasFbPixels && now - lastLogPoll >= 350L) {
                    lastLogPoll = now
                    updateBootProgress(fbFile?.parentFile)
                }
                if (VineRuntime.isLoaded && runCatching { VineRuntime.isBanyanGpuActive() }.getOrDefault(false)) {
                    // Skip the boot splash immediately when re-entering an already-booted session.
                    val bootReady = vmManager.isSessionBooted(instanceId) || bootProgress >= 0.99f || (now - bootStartMs >= 38_000L)
                    if (bootReady && !hasFbPixels) {
                        bootProgress = 1.0f
                        bootStage = "Mali-G615 GLES2 active (${fbW}×${fbH})"
                        bootError = null
                        hasFbPixels = true
                        vmManager.markSessionBooted(instanceId)
                    } else if (hasFbPixels) {
                        vmManager.markSessionBooted(instanceId)
                    }
                    delay(if (hasFbPixels) 1000L else 200L)
                    continue
                }
                val targetSurface = synchronized(lock) { surface }
                if (fbFile != null && fbFile.isFile && fbFile.length() >= expectedBytes) {
                    runCatching {
                        // Try zero-copy GPU path first
                        if (hasFbPixels && VineRuntime.isLoaded &&
                            runCatching { VineRuntime.presentBanyanRgbaGpu(fbFile.absolutePath, fbW, fbH) }.getOrDefault(false)
                        ) {
                            delay(16L)
                            return@runCatching
                        }
                        // Keep the mapping alive — only re-map when the file path changes
                        if (lastMappedPath != fbFile.absolutePath || mappedBuf == null) {
                            mappedRaf?.close()
                            val raf = java.io.RandomAccessFile(fbFile, "r")
                            mappedBuf = raf.channel.map(java.nio.channels.FileChannel.MapMode.READ_ONLY, 0L, expectedBytes)
                            mappedRaf = raf
                            lastMappedPath = fbFile.absolutePath
                        }
                        val mapped = mappedBuf!!
                        var nonZero = hasFbPixels
                        if (!nonZero) {
                            val topLimit = minOf(expectedBytes.toInt(), 262_144)
                            var probe = 0
                            while (probe < topLimit) {
                                if (mapped.getInt(probe) != 0) { nonZero = true; break }
                                probe += 64
                            }
                            if (!nonZero) {
                                probe = topLimit
                                while (probe < expectedBytes.toInt()) {
                                    if (mapped.getInt(probe) != 0) { nonZero = true; break }
                                    probe += 4096
                                }
                            }
                        }
                        if (nonZero) {
                            bootProgress = 1.0f
                            bootStage = "Display active (${fbW}×${fbH})"
                            bootError = null
                            hasFbPixels = true
                            vmManager.markSessionBooted(instanceId)
                            val presentedOnGpu = VineRuntime.isLoaded &&
                                runCatching { VineRuntime.presentBanyanRgbaGpu(fbFile.absolutePath, fbW, fbH) }.getOrDefault(false)
                            if (!presentedOnGpu && targetSurface != null && targetSurface.isValid) {
                                // Reuse bitmap across frames — no per-frame allocation
                                val bmp = bitmap ?: Bitmap.createBitmap(fbW, fbH, Bitmap.Config.ARGB_8888).also { bitmap = it }
                                mapped.position(0)
                                bmp.copyPixelsFromBuffer(mapped)
                                val canvas: android.graphics.Canvas = targetSurface.lockCanvas(null)
                                try {
                                    canvas.drawBitmap(bmp, null, android.graphics.Rect(0, 0, canvas.width, canvas.height), null)
                                } finally {
                                    targetSurface.unlockCanvasAndPost(canvas)
                                }
                            }
                        }
                    }
                }
                delay(16L)
            }
        } finally {
            mappedRaf?.runCatching { close() }
        }
    }

    private fun readTailAscii(file: File, maxBytes: Int = 8192): String {
        if (!file.isFile) return ""
        return runCatching {
            RandomAccessFile(file, "r").use { raf ->
                val len = raf.length()
                val readLen = minOf(len, maxBytes.toLong()).toInt()
                if (readLen <= 0) return@use ""
                raf.seek(len - readLen)
                val buf = ByteArray(readLen)
                raf.readFully(buf)
                String(buf, Charsets.ISO_8859_1)
            }
        }.getOrDefault("")
    }

    private fun updateBootProgress(instanceDir: File?) {
        val con = consoleText
        val mainLog = instanceDir?.let { readTailAscii(File(it, "rootfs/dev/log/main"), 65_536) }.orEmpty()
        val sysLog = instanceDir?.let { readTailAscii(File(it, "rootfs/dev/log/system"), 16_384) }.orEmpty()

        var p = 0.05f
        var stage = "Starting Banyan A32 JIT…"
        if (con.contains("Rootfs ready") || con.contains("Android 4.4.2")) {
            p = 0.15f; stage = "Android rootfs ready"
        }
        if (con.contains("Starting servicemanager")) {
            p = 0.25f; stage = "Starting servicemanager & Binder broker…"
        }
        if (con.contains("Starting installd") || con.contains("Starting mediaserver")) {
            p = 0.35f; stage = "Starting installd & mediaserver…"
        }
        if (con.contains("Starting SurfaceFlinger")) {
            p = 0.45f; stage = "Starting SurfaceFlinger…"
        }
        if (mainLog.contains("PixelFlinger") || mainLog.contains("EGLSurface")) {
            p = 0.52f; stage = "PixelFlinger 1.4 display ready"
        }
        if (con.contains("Starting Zygote") || mainLog.contains("Preloading classes")) {
            p = 0.60f; stage = "Zygote preloading classes…"
        }
        if (mainLog.contains("Preloading resources") || mainLog.contains("toast_frame") || mainLog.contains("preloaded 274")) {
            p = 0.70f; stage = "Preloading Android resources…"
        }
        if (mainLog.contains("SystemServer") || sysLog.contains("SystemServer") || sysLog.contains("system_server")) {
            p = 0.78f; stage = "Starting SystemServer…"
        }
        if (sysLog.contains("Package Manager") || mainLog.contains("Time to scan packages")) {
            p = 0.84f; stage = "Scanning system packages…"
        }
        if (sysLog.contains("Window Manager") || sysLog.contains("Input Manager")) {
            p = 0.90f; stage = "Starting WindowManager & InputManager…"
        }
        if (sysLog.contains("System now ready") || sysLog.contains("registerStatusBar") || mainLog.contains("PhoneStatusBar")) {
            p = maxOf(p, 0.95f); stage = "Launching SystemUI & Home…"
        }
        if (mainLog.contains("Boot is finished") || mainLog.contains("Displayed com.android.launcher")) {
            p = 1.0f; stage = "Android ready (${guestWidth}×${guestHeight})"
        }
        if (hasFbPixels) {
            p = 1.0f; stage = "Display active (${guestWidth}×${guestHeight})"
        }
        bootProgress = maxOf(bootProgress, p)
        bootStage = stage
        val errLine = con.lineSequence()
            .map { it.trim() }
            .lastOrNull {
                (it.contains("Unhandled SIGSEGV") ||
                    it.contains("exception here") ||
                    it.contains("libc++abi: terminating") ||
                    (it.contains("failed to load") && !it.contains("memtrack module")))
            }
        bootError = errLine
    }

    fun sendConsoleCommand(line: String) {
        val id = instance?.id ?: return
        viewModelScope.launch(Dispatchers.IO) {
            vmManager.sendConsoleInput(id, line)
        }
    }

    private fun sendBanyanKeyPulse(linuxKeyCode: Int) {
        val sid = instance?.id?.let { vmManager.sessionId(it) } ?: return
        if (sid.isEmpty() || !VineRuntime.isLoaded) return
        viewModelScope.launch(Dispatchers.IO) {
            keyMutex.withLock {
                VineRuntime.sendBanyanKey(sid, linuxKeyCode, true)
                delay(32L)
                VineRuntime.sendBanyanKey(sid, linuxKeyCode, false)
            }
        }
    }

    fun pressBack() {
        sendBanyanKeyPulse(158 /* KEY_BACK */)
        if (isVncMode) onVncKey(0xFF1B, 0x01) else pressKey(KeyEvent.KEYCODE_BACK)
    }

    fun pressHome() {
        sendBanyanKeyPulse(172 /* KEY_HOME */)
        if (isVncMode) onVncKey(0xFF50, 0xE047) else pressKey(KeyEvent.KEYCODE_HOME)
    }

    fun pressRecents() {
        sendBanyanKeyPulse(580 /* KEY_APPSELECT */)
        if (isVncMode) onVncKey(0xFF0D, 0x1C) else pressKey(KeyEvent.KEYCODE_APP_SWITCH)
    }

    private fun pressKey(keycode: Int) {
        val id = instance?.id ?: return
        viewModelScope.launch { vmManager.pressKey(id, keycode) }
    }

    fun stopInstance() {
        val current = instance ?: return
        vmManager.stopInstance(current)
    }

    private fun guestSdcardRoot(): File? {
        val id = instance?.id ?: return null
        val root = File(context.filesDir, "instances/$id/rootfs/sdcard")
        if (!root.exists()) root.mkdirs()
        return root
    }

    private fun resolveGuestDir(relPath: String): File? {
        val root = guestSdcardRoot() ?: return null
        val rootCanon = root.canonicalFile
        val candidate = if (relPath.isBlank()) root else File(root, relPath)
        val candCanon = candidate.canonicalFile
        if (candCanon.path != rootCanon.path && !candCanon.path.startsWith(rootCanon.path + File.separator)) {
            return null
        }
        return candCanon
    }

    fun refreshGuestFiles(relPath: String = fileBrowserPath) {
        viewModelScope.launch(Dispatchers.IO) {
            val root = guestSdcardRoot()?.canonicalFile ?: return@launch
            val dir = resolveGuestDir(relPath) ?: root
            if (!dir.isDirectory) return@launch
            val newRel = if (dir.path == root.path) "" else dir.path.removePrefix(root.path + File.separator)
            val items = dir.listFiles().orEmpty()
                .map { f ->
                    GuestFileEntry(
                        name = f.name,
                        relativePath = if (newRel.isEmpty()) f.name else "$newRel/${f.name}",
                        isDirectory = f.isDirectory,
                        sizeBytes = if (f.isFile) f.length() else 0L,
                    )
                }
                .sortedWith(compareByDescending<GuestFileEntry> { it.isDirectory }.thenBy { it.name.lowercase() })
            fileBrowserPath = newRel
            fileBrowserEntries = items
        }
    }

    fun openGuestParentDir() {
        val parent = fileBrowserPath.substringBeforeLast('/', missingDelimiterValue = "")
        refreshGuestFiles(parent)
    }

    fun importGuestFiles(uris: List<Uri>) {
        if (uris.isEmpty()) return
        viewModelScope.launch(Dispatchers.IO) {
            val dir = resolveGuestDir(fileBrowserPath) ?: return@launch
            fileBrowserBusy = true
            var ok = 0
            var fail = 0
            val importedRelPaths = mutableListOf<String>()
            for (uri in uris) {
                runCatching {
                    val displayName = resolveUriDisplayName(uri) ?: "imported_${System.currentTimeMillis()}"
                    val safeName = displayName.replace(Regex("[/\\\\]"), "_").ifBlank { "file" }
                    val dst = File(dir, safeName)
                    context.contentResolver.openInputStream(uri)?.use { inp ->
                        dst.outputStream().use { out -> inp.copyTo(out) }
                    } ?: error("unreadable uri")
                    dst.setReadable(true, false)
                    dst.setWritable(true, false)
                    val rel = if (fileBrowserPath.isEmpty()) safeName else "$fileBrowserPath/$safeName"
                    importedRelPaths.add(rel)
                    ok++
                }.onFailure { fail++ }
            }
            if (importedRelPaths.isNotEmpty()) {
                triggerGuestMediaScan(importedRelPaths)
            }
            fileBrowserBusy = false
            fileBrowserMessage = if (fail == 0) "Imported $ok file(s) to /sdcard/${fileBrowserPath}" else "Imported $ok, failed $fail"
            refreshGuestFiles(fileBrowserPath)
        }
    }

    private fun triggerGuestMediaScan(relPaths: List<String>) {
        val current = instance ?: return
        val instDir = File(context.filesDir, "instances/${current.id}")
        val rootfs = File(instDir, "rootfs")
        val binderSock = File(instDir, "binder.sock")
        if (!binderSock.exists()) return
        val nativeDir = File(context.applicationInfo.nativeLibraryDir)
        val isArm64 = File(rootfs, "system/bin/app_process64").isFile
        val runnerBin = if (isArm64 && File(nativeDir, "libvine_urun.so").exists()) {
            File(nativeDir, "libvine_urun.so")
        } else {
            File(nativeDir, "libbanyan_a32.so")
        }
        if (!runnerBin.exists()) return
        val bcp = if (isArm64) {
            "/system/framework/core-libart.jar:/system/framework/conscrypt.jar:/system/framework/okhttp.jar:/system/framework/core-junit.jar:/system/framework/bouncycastle.jar:/system/framework/ext.jar:/system/framework/framework.jar:/system/framework/telephony-common.jar:/system/framework/voip-common.jar:/system/framework/ims-common.jar:/system/framework/mms-common.jar:/system/framework/android.policy.jar:/system/framework/apache-xml.jar"
        } else {
            "/system/framework/core.jar:/system/framework/conscrypt.jar:/system/framework/okhttp.jar:/system/framework/core-junit.jar:/system/framework/bouncycastle.jar:/system/framework/ext.jar:/system/framework/framework.jar:/system/framework/framework2.jar:/system/framework/telephony-common.jar:/system/framework/voip-common.jar:/system/framework/mms-common.jar:/system/framework/android.policy.jar:/system/framework/services.jar:/system/framework/apache-xml.jar:/system/framework/webviewchromium.jar"
        }
        val storagePrefix = if (isArm64) "/storage/sdcard" else "/sdcard"
        val sid = vmManager.sessionId(current.id).orEmpty()
        for (rel in relPaths) {
            runCatching {
                val fileUri = Uri.fromFile(File("$storagePrefix/$rel")).toString()
                val pb = ProcessBuilder(
                    runnerBin.absolutePath,
                    "/system/bin/sh",
                    "/system/bin/am",
                    "broadcast",
                    "-a",
                    "android.intent.action.MEDIA_SCANNER_SCAN_FILE",
                    "-d",
                    fileUri,
                )
                    .directory(instDir)
                    .redirectErrorStream(true)
                pb.environment().apply {
                    if (!isArm64) put("LD_LIBRARY_PATH", nativeDir.absolutePath)
                    put("PATH", "/system/bin:/sbin:/vendor/bin")
                    put("BANYAN_ROOTFS", rootfs.absolutePath)
                    put("BANYAN_DATA", File(rootfs, "data").absolutePath)
                    put("BANYAN_TMP", File(instDir, "tmp").also { it.mkdirs() }.absolutePath)
                    put("BANYAN_BINDER_SOCK", binderSock.absolutePath)
                    put("BANYAN_SESSION_ID", sid)
                    put("ANDROID_ROOT", "/system")
                    put("ANDROID_DATA", "/data")
                    put("EXTERNAL_STORAGE", storagePrefix)
                    put("BOOTCLASSPATH", bcp)
                }
                val p = pb.start()
                p.waitFor(4, java.util.concurrent.TimeUnit.SECONDS)
                p.destroy()
            }
        }
    }

    fun exportGuestFile(entry: GuestFileEntry, dstUri: Uri) {
        viewModelScope.launch(Dispatchers.IO) {
            val src = resolveGuestDir(entry.relativePath) ?: return@launch
            if (!src.isFile) return@launch
            fileBrowserBusy = true
            runCatching {
                context.contentResolver.openOutputStream(dstUri)?.use { out ->
                    src.inputStream().use { inp -> inp.copyTo(out) }
                } ?: error("unwritable destination")
                fileBrowserMessage = "Exported ${entry.name}"
            }.onFailure {
                fileBrowserMessage = "Export failed: ${it.message}"
            }
            fileBrowserBusy = false
        }
    }

    fun createGuestFolder(name: String) {
        val clean = name.trim().replace(Regex("[/\\\\]"), "_")
        if (clean.isEmpty()) return
        viewModelScope.launch(Dispatchers.IO) {
            val dir = resolveGuestDir(fileBrowserPath) ?: return@launch
            val created = File(dir, clean).mkdirs()
            fileBrowserMessage = if (created) "Created folder $clean" else "Could not create $clean"
            refreshGuestFiles(fileBrowserPath)
        }
    }

    fun deleteGuestEntry(entry: GuestFileEntry) {
        viewModelScope.launch(Dispatchers.IO) {
            val target = resolveGuestDir(entry.relativePath) ?: return@launch
            val root = guestSdcardRoot()?.canonicalFile ?: return@launch
            if (target.path == root.path) return@launch
            val deleted = if (target.isDirectory) target.deleteRecursively() else target.delete()
            fileBrowserMessage = if (deleted) "Deleted ${entry.name}" else "Failed to delete ${entry.name}"
            refreshGuestFiles(fileBrowserPath)
        }
    }

    fun installGuestApk(entry: GuestFileEntry) {
        val current = instance ?: return
        if (entry.isDirectory || !entry.name.endsWith(".apk", ignoreCase = true)) return
        viewModelScope.launch(Dispatchers.IO) {
            val instDir = File(context.filesDir, "instances/${current.id}")
            val rootfs = File(instDir, "rootfs")
            val nativeDir = File(context.applicationInfo.nativeLibraryDir)
            val a32Bin = File(nativeDir, "libbanyan_a32.so")
            val binderSock = File(instDir, "binder.sock")
            val isArm64 = File(rootfs, "system/bin/app_process64").isFile
            val urunBin = File(nativeDir, "libvine_urun.so")
            val runnerBin = if (isArm64 && urunBin.exists()) urunBin else a32Bin
            if (!runnerBin.exists() || !binderSock.exists()) {
                fileBrowserMessage = "Start the instance first to install APKs."
                return@launch
            }
            fileBrowserBusy = true
            fileBrowserMessage = "Installing ${entry.name}…"
            val guestApkPath = (if (isArm64) "/storage/sdcard/" else "/sdcard/") + entry.relativePath
            val bcp = if (isArm64) {
                "/system/framework/core-libart.jar:/system/framework/conscrypt.jar:/system/framework/okhttp.jar:/system/framework/core-junit.jar:/system/framework/bouncycastle.jar:/system/framework/ext.jar:/system/framework/framework.jar:/system/framework/telephony-common.jar:/system/framework/voip-common.jar:/system/framework/ims-common.jar:/system/framework/mms-common.jar:/system/framework/android.policy.jar:/system/framework/apache-xml.jar"
            } else {
                "/system/framework/core.jar:/system/framework/conscrypt.jar:/system/framework/okhttp.jar:/system/framework/core-junit.jar:/system/framework/bouncycastle.jar:/system/framework/ext.jar:/system/framework/framework.jar:/system/framework/framework2.jar:/system/framework/telephony-common.jar:/system/framework/voip-common.jar:/system/framework/mms-common.jar:/system/framework/android.policy.jar:/system/framework/services.jar:/system/framework/apache-xml.jar:/system/framework/webviewchromium.jar"
            }
            val resultText = runCatching {
                // /system/bin/pm has no #!/system/bin/sh shebang, so invoke it through /system/bin/sh explicitly.
                val pb = ProcessBuilder(runnerBin.absolutePath, "/system/bin/sh", "/system/bin/pm", "install", "-r", guestApkPath)
                    .directory(instDir)
                    .redirectErrorStream(true)
                pb.environment().apply {
                    put("LD_LIBRARY_PATH", nativeDir.absolutePath)
                    put("PATH", "/system/bin:/sbin:/vendor/bin")
                    put("BANYAN_ROOTFS", rootfs.absolutePath)
                    put("BANYAN_DATA", File(rootfs, "data").absolutePath)
                    put("BANYAN_TMP", File(instDir, "tmp").also { it.mkdirs() }.absolutePath)
                    put("BANYAN_BINDER_SOCK", binderSock.absolutePath)
                    put("BANYAN_SESSION_ID", vmManager.sessionId(current.id).orEmpty())
                    put("ANDROID_ROOT", "/system")
                    put("ANDROID_DATA", "/data")
                    put("EXTERNAL_STORAGE", "/sdcard")
                    put("BOOTCLASSPATH", bcp)
                }
                val p = pb.start()
                val out = p.inputStream.bufferedReader().readText().trim()
                val rc = p.waitFor()
                if (rc == 0 && out.contains("Success", ignoreCase = true)) {
                    "Installed ${entry.name}"
                } else {
                    "Install failed (${entry.name}): ${out.lineSequence().lastOrNull().orEmpty().take(90)}"
                }
            }.getOrElse { "Install error: ${it.message}" }
            fileBrowserBusy = false
            fileBrowserMessage = resultText
        }
    }

    fun clearFileBrowserMessage() {
        fileBrowserMessage = null
    }

    private fun resolveUriDisplayName(uri: Uri): String? = runCatching {
        context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
            if (c.moveToFirst()) c.getString(0) else null
        }
    }.getOrNull() ?: uri.lastPathSegment?.substringAfterLast('/')

    override fun onCleared() {
        closeDisplay()
        vncPointerCtx.close()
        vncPointerExecutor.shutdown()
    }

    companion object {
        private const val OPEN_RETRY_MS = 500L
        private const val INFO_POLL_MS = 400L
        private const val PRESENTER_NONE = -1
        private const val PRESENTER_UNKNOWN = -2
    }
}

data class GuestFileEntry(
    val name: String,
    val relativePath: String,
    val isDirectory: Boolean,
    val sizeBytes: Long,
)
