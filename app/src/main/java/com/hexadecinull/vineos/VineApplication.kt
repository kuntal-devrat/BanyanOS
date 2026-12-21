package com.hexadecinull.vineos

import android.app.Application
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import android.os.Build
import android.os.StrictMode
import com.hexadecinull.vineos.data.models.LogLevel
import com.hexadecinull.vineos.data.repository.AppPreferences
import com.hexadecinull.vineos.util.GpuSupport
import com.hexadecinull.vineos.util.LocaleHelper
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.HiltAndroidApp
import java.io.File
import javax.inject.Inject
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Process start: sets up Hilt, logging and the engine, and warms the graphics probe in the background. */
@HiltAndroidApp
class VineApplication : Application() {
    @Inject lateinit var prefs: AppPreferences

    private val appScope = CoroutineScope(SupervisorJob() + Dispatchers.Default)

    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(LocaleHelper.wrap(base))
    }

    override fun onCreate() {
        super.onCreate()
        createNotificationChannels()
        val android = "Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})"
        VineLog.i(VineLog.TAG_ENGINE, "BanyanOS ${BuildConfig.VERSION_NAME} started on $android, ${Build.SUPPORTED_ABIS.joinToString()}")
        appScope.launch {
            combine(prefs.settings.map { it.logLevel to it.logToFile }, prefs.debugSettings.map { it.verboseLogging }) { pair, verbose ->
                Triple(if (verbose) LogLevel.VERBOSE else pair.first, pair.second, verbose)
            }.distinctUntilChanged().collect { (level, toFile, _) ->
                VineLog.minLevel = level
                VineLog.enableFile(if (toFile) File(cacheDir, "logs") else null)
            }
        }
        appScope.launch { prefs.debugSettings.map { it.strictMode }.distinctUntilChanged().collect { applyStrictMode(it) } }
        appScope.launch { logGraphicsSupport() }
    }

    private suspend fun applyStrictMode(on: Boolean) = withContext(Dispatchers.Main) {
        if (on) {
            StrictMode.setThreadPolicy(StrictMode.ThreadPolicy.Builder().detectAll().penaltyLog().build())
            StrictMode.setVmPolicy(StrictMode.VmPolicy.Builder().detectAll().penaltyLog().build())
        } else {
            StrictMode.setThreadPolicy(StrictMode.ThreadPolicy.LAX)
            StrictMode.setVmPolicy(StrictMode.VmPolicy.LAX)
        }
    }

    // The probe loads the Vulkan loader once, and the result is cached for the settings screens
    private fun logGraphicsSupport() {
        val gpu = GpuSupport.detect(this)
        val vulkan = if (gpu.vulkanUsable) {
            "Vulkan ${gpu.vulkanVersion} on ${gpu.vulkanDevice}"
        } else {
            "no usable Vulkan (${gpu.vulkanNote.ifEmpty { "not declared by the device" }})"
        }
        VineLog.i(VineLog.TAG_ENGINE, "Graphics: OpenGL ES ${gpu.gles}, $vulkan")
    }

    private fun createNotificationChannels() {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL_VM_RUNNING, getString(R.string.channel_vm_name), NotificationManager.IMPORTANCE_LOW).apply {
                description = getString(R.string.channel_vm_desc)
                setShowBadge(false)
            },
        )
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL_ROM_DOWNLOAD, getString(R.string.channel_rom_name), NotificationManager.IMPORTANCE_LOW).apply {
                description = getString(R.string.channel_rom_desc)
                setShowBadge(false)
            },
        )
    }

    companion object {
        const val CHANNEL_VM_RUNNING = "vine_vm_running"
        const val CHANNEL_ROM_DOWNLOAD = "vine_rom_download"
    }
}
