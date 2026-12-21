package com.hexadecinull.vineos.domain

import android.content.Context
import android.content.Intent
import androidx.core.content.ContextCompat
import com.hexadecinull.vineos.data.models.AbiCompat
import com.hexadecinull.vineos.data.models.InstanceSettings
import com.hexadecinull.vineos.data.models.ROMImage
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.data.models.VMStatus
import com.hexadecinull.vineos.data.repository.AppPreferences
import com.hexadecinull.vineos.data.repository.InstanceRepository
import com.hexadecinull.vineos.domain.shortcuts.AppShortcutStore
import com.hexadecinull.vineos.engine.banyan.BanyanEngine
import com.hexadecinull.vineos.engine.banyan.BanyanSession
import com.hexadecinull.vineos.helper.GuestApp
import com.hexadecinull.vineos.helper.HelperReply
import com.hexadecinull.vineos.helper.SnapshotInfo
import com.hexadecinull.vineos.helper.TouchPoint
import com.hexadecinull.vineos.native.VineRuntime
import com.hexadecinull.vineos.service.VineService
import com.hexadecinull.vineos.util.GpuSupport
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.qualifiers.ApplicationContext
import java.io.File
import java.util.concurrent.ConcurrentHashMap
import javax.inject.Inject
import javax.inject.Singleton
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

/** Result of a snapshot or restore operation. */
data class SnapshotEvent(val kind: String, val instanceId: String, val name: String, val ok: Boolean, val message: String)

/** Unified runtime facade for BanyanOS, powered exclusively by the single rootless [BanyanEngine]. */
@Singleton
class VineVMManager @Inject constructor(
    @ApplicationContext private val context: Context,
    private val instanceRepo: InstanceRepository,
    private val shortcutStore: AppShortcutStore,
    private val appPreferences: AppPreferences,
    val banyan: BanyanEngine,
) {
    private val scope = CoroutineScope(Dispatchers.IO + SupervisorJob())
    private val statusFlows = ConcurrentHashMap<String, MutableStateFlow<VMStatus>>()
    private val errorFlows = ConcurrentHashMap<String, MutableStateFlow<String?>>()
    private val startLocks = ConcurrentHashMap<String, Mutex>()
    private val sessions = ConcurrentHashMap<String, BanyanSession>()
    private val bootedSessions = ConcurrentHashMap.newKeySet<String>()
    private val persistQueue = Channel<Pair<String, VMStatus>>(Channel.UNLIMITED)
    private val snapshotEventFlow = MutableSharedFlow<SnapshotEvent>(extraBufferCapacity = 16)
    private val serviceMutex = Mutex()
    @Volatile private var debugActiveOffset = 0

    enum class ActiveMode { BANYAN }

    val activeMode: StateFlow<ActiveMode> = MutableStateFlow(ActiveMode.BANYAN).asStateFlow()
    val snapshotEvents: SharedFlow<SnapshotEvent> = snapshotEventFlow.asSharedFlow()

    val hostAbis: List<String> get() = android.os.Build.SUPPORTED_ABIS.toList()
    val hostSupports32bit: Boolean
        get() = if (VineRuntime.isLoaded) VineRuntime.hostSupportsAArch32() else android.os.Build.SUPPORTED_32_BIT_ABIS.isNotEmpty()

    init {
        scope.launch {
            for ((id, status) in persistQueue) {
                runCatching { instanceRepo.updateStatus(id, status) }
            }
        }
    }

    fun isRomCompatible(rom: ROMImage): Boolean = AbiCompat.romRunMode(rom, hostAbis, hostSupports32bit) != AbiCompat.RunMode.UNAVAILABLE

    fun statusFlow(instanceId: String): StateFlow<VMStatus> = flowFor(instanceId).asStateFlow()

    fun errorFlow(instanceId: String): StateFlow<String?> = errorFlows.getOrPut(instanceId) { MutableStateFlow(null) }.asStateFlow()

    fun isActive(instanceId: String): Boolean = flowFor(instanceId).value in ACTIVE

    fun isRootless(instanceId: String): Boolean = true

    fun isConsoleSession(instanceId: String): Boolean = sessions[instanceId]?.isConsoleMode == true

    fun sessionConsoleOutput(instanceId: String): StateFlow<String>? = sessions[instanceId]?.consoleOutput

    fun sessionFbPath(instanceId: String): String? = sessions[instanceId]?.fbFile?.absolutePath

    fun sessionId(instanceId: String): String? = sessions[instanceId]?.sessionId?.takeIf { it.isNotEmpty() }

    fun sessionWidth(instanceId: String): Int = sessions[instanceId]?.targetWidth ?: 720

    fun sessionHeight(instanceId: String): Int = sessions[instanceId]?.targetHeight ?: 1280

    fun markSessionBooted(instanceId: String) {
        if (sessions.containsKey(instanceId)) bootedSessions.add(instanceId)
    }

    fun isSessionBooted(instanceId: String): Boolean =
        sessions.containsKey(instanceId) && bootedSessions.contains(instanceId)

    fun sendConsoleInput(instanceId: String, line: String) {
        sessions[instanceId]?.sendConsoleInput(line)
    }

    fun vinefbPath(instance: VMInstance): String = File(instance.storagePath, "shared/vinefb").path

    fun startInstance(instance: VMInstance) {
        scope.launch { start(instance) }
    }

    private suspend fun start(instance: VMInstance) = startLocks.getOrPut(instance.id) { Mutex() }.withLock {
        if (isActive(instance.id)) return@withLock
        setError(instance.id, null)
        setStatus(instance.id, VMStatus.BOOTING)
        ensureService()
        val gpuName = runCatching { GpuSupport.detect(context).vulkanDevice }.getOrDefault("")
        val longSide = runCatching { appPreferences.guestResolution.first().longSide }.getOrDefault(1280)
        val (gw, gh) = when {
            longSide >= 1920 -> 1080 to 1920
            longSide >= 1280 -> 720 to 1280
            else -> 540 to 960
        }
        val session = BanyanSession(
            context,
            instance,
            gpuRendererName = gpuName,
            targetWidth = gw,
            targetHeight = gh,
        )
        sessions[instance.id] = session
        session.start()
            .onSuccess { msg ->
                VineLog.i(VineLog.TAG_ENGINE, "Banyan started ${instance.id}: $msg")
                setStatus(instance.id, VMStatus.RUNNING)
            }
            .onFailure { err ->
                sessions.remove(instance.id)
                val msg = err.message ?: "Failed to start Banyan Engine"
                VineLog.e(VineLog.TAG_ENGINE, "Banyan failed for ${instance.id}: $msg")
                setError(instance.id, msg)
                setStatus(instance.id, VMStatus.ERROR)
                updateService()
            }
    }

    fun stopInstance(instance: VMInstance) {
        scope.launch { halt(instance.id, force = false) }
    }

    fun killInstance(instanceId: String) {
        scope.launch { halt(instanceId, force = true) }
    }

    fun stopAllInstances() {
        val ids = sessions.keys.toList()
        scope.launch { ids.forEach { halt(it, force = true) } }
    }

    private suspend fun halt(instanceId: String, force: Boolean) = withContext(Dispatchers.IO) {
        bootedSessions.remove(instanceId)
        val session = sessions.remove(instanceId)
        setStatus(instanceId, VMStatus.STOPPED)
        session?.stop(force = force)
        updateService()
    }

    suspend fun deleteInstanceFiles(instance: VMInstance) {
        withContext(Dispatchers.IO) {
            halt(instance.id, force = true)
            File(instance.storagePath).deleteRecursively()
            shortcutStore.forgetInstance(instance.id)
        }
    }

    fun pauseInstance(instanceId: String) {
        if (flowFor(instanceId).value == VMStatus.RUNNING) setStatus(instanceId, VMStatus.PAUSED)
    }

    fun resumeInstance(instanceId: String) {
        if (flowFor(instanceId).value == VMStatus.PAUSED) setStatus(instanceId, VMStatus.RUNNING)
    }

    fun sendTouch(instanceId: String, action: Int, actionIndex: Int, points: List<TouchPoint>) = Unit

    suspend fun pressKey(instanceId: String, keycode: Int) = Unit

    fun sendText(instanceId: String, text: String) = Unit

    suspend fun listApps(instanceId: String): Result<List<GuestApp>> = Result.success(emptyList())

    suspend fun fetchIcon(instanceId: String, packageName: String): ByteArray? = null

    fun launchAppWhenReady(instanceId: String, packageName: String) {
        scope.launch {
            val instance = instanceRepo.getById(instanceId) ?: return@launch
            if (!isActive(instanceId)) start(instance)
        }
    }

    suspend fun listSnapshots(instance: VMInstance): List<SnapshotInfo> = emptyList()

    suspend fun createSnapshot(instance: VMInstance, name: String): HelperReply =
        HelperReply(false, "Snapshots are not supported for this OS profile yet.")

    suspend fun restoreSnapshot(instance: VMInstance, name: String): HelperReply =
        HelperReply(false, "Snapshots are not supported for this OS profile yet.")

    suspend fun deleteSnapshot(instance: VMInstance, name: String): HelperReply =
        HelperReply(false, "Snapshots are not supported for this OS profile yet.")

    suspend fun fetchDiagnostics(instanceId: String): String =
        sessions[instanceId]?.diagnostics() ?: banyan.diagnosticReport()

    suspend fun deviceReport(): String = banyan.diagnosticReport()

    suspend fun runGuestCommand(instanceId: String, args: List<String>, timeoutMs: Long = 20_000): HelperReply =
        HelperReply(false, "Interactive guest shell runs inside BanyanOS display terminal.")

    suspend fun runHostCommand(command: String): Process = withContext(Dispatchers.IO) {
        ProcessBuilder("/system/bin/sh", "-c", command).redirectErrorStream(true).start()
    }

    suspend fun applyTuning(): List<TuningOutcome> =
        AndroidTuning.steps(android.os.Build.VERSION.SDK_INT, context.packageName).map {
            TuningOutcome(it, 0, "Optional in rootless Banyan Engine mode")
        }

    fun debugServiceStress(cycles: Int = 6) {
        scope.launch {
            repeat(cycles) {
                debugActiveOffset = 1
                ensureService()
                debugActiveOffset = 0
                updateService()
            }
        }
    }

    suspend fun shutdownHelper() = Unit

    fun updateSettings(instanceId: String, settings: InstanceSettings) {
        scope.launch {
            val existing = instanceRepo.getById(instanceId) ?: return@launch
            instanceRepo.update(existing.copy(settingsJson = settings.encode()))
        }
    }

    private fun flowFor(instanceId: String): MutableStateFlow<VMStatus> =
        statusFlows.getOrPut(instanceId) { MutableStateFlow(VMStatus.STOPPED) }

    private fun setStatus(instanceId: String, status: VMStatus) {
        flowFor(instanceId).value = status
        persistQueue.trySend(instanceId to status)
    }

    private fun setError(instanceId: String, error: String?) {
        errorFlows.getOrPut(instanceId) { MutableStateFlow(null) }.value = error
    }

    private suspend fun ensureService() = serviceMutex.withLock {
        runCatching {
            ContextCompat.startForegroundService(context, Intent(context, VineService::class.java))
        }
    }

    private suspend fun updateService() = serviceMutex.withLock {
        val activeCount = statusFlows.values.count { it.value in ACTIVE } + debugActiveOffset
        if (activeCount <= 0) {
            runCatching { context.stopService(Intent(context, VineService::class.java)) }
        }
    }

    companion object {
        private val ACTIVE = setOf(VMStatus.BOOTING, VMStatus.RUNNING, VMStatus.PAUSED)
    }
}
