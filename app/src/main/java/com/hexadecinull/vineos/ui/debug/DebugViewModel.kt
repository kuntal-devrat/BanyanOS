package com.hexadecinull.vineos.ui.debug

import android.content.Context
import android.content.Intent
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.DebugSettings
import com.hexadecinull.vineos.data.repository.AppPreferences
import com.hexadecinull.vineos.domain.VineVMManager
import com.hexadecinull.vineos.engine.banyan.BanyanEngine
import com.hexadecinull.vineos.ui.components.shareTextIntent
import com.hexadecinull.vineos.util.GpuSupport
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.lifecycle.HiltViewModel
import dagger.hilt.android.qualifiers.ApplicationContext
import javax.inject.Inject
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

@HiltViewModel
class DebugViewModel @Inject constructor(
    @ApplicationContext private val context: Context,
    private val prefs: AppPreferences,
    private val vm: VineVMManager,
    private val banyan: BanyanEngine,
    private val bundle: DiagnosticsBundle,
) : ViewModel() {
    val debug: StateFlow<DebugSettings> = prefs.debugSettings.stateIn(viewModelScope, SharingStarted.Eagerly, DebugSettings())

    fun update(transform: (DebugSettings) -> DebugSettings) {
        viewModelScope.launch { prefs.updateDebug(transform) }
    }

    fun stressService() = vm.debugServiceStress()

    fun stopHelper() = Unit

    fun recheckRoot() {
        VineLog.i(VineLog.TAG_ENGINE, "Banyan Engine is rootless by design.")
    }

    fun probeRoot() = recheckRoot()

    fun logRootManagers() = recheckRoot()

    fun logTuningSteps() {
        VineLog.i(VineLog.TAG_ENGINE, banyan.diagnosticReport())
    }

    fun logGpu() {
        VineLog.i(VineLog.TAG_ENGINE, GpuSupport.detect(context).toString())
    }

    fun logSelfTest() {
        viewModelScope.launch {
            val s = banyan.summary()
            VineLog.i(VineLog.TAG_ENGINE, "Banyan summary: $s")
        }
    }

    fun dumpReport() {
        viewModelScope.launch {
            vm.deviceReport().lines().forEach { VineLog.i(VineLog.TAG_ENGINE, it) }
        }
    }

    fun dumpSettings() {
        viewModelScope.launch {
            VineLog.i(VineLog.TAG_ENGINE, prefs.settings.first().toString())
            VineLog.i(VineLog.TAG_ENGINE, prefs.debugSettings.first().toString())
        }
    }

    suspend fun exportIntent(): Intent? {
        val text = bundle.build()
        return withContext(Dispatchers.IO) { shareTextIntent(context, "banyanos-diagnostics.txt", text) }
    }

    fun refreshShizuku() = Unit

    fun resetOnboarding() {
        viewModelScope.launch { prefs.update { it.copy(onboardingDone = false, onboardingVersion = 0) } }
    }

    fun resetAllSettings() {
        viewModelScope.launch {
            prefs.update { AppSettings(onboardingDone = it.onboardingDone, onboardingVersion = it.onboardingVersion) }
            prefs.updateDebug { DebugSettings() }
        }
    }

    fun resetDebugSettings() {
        viewModelScope.launch { prefs.updateDebug { DebugSettings() } }
    }

    fun clearLogs() = VineLog.clear()

    fun logTestLines() {
        VineLog.v("debug", "verbose test line")
        VineLog.d("debug", "debug test line")
        VineLog.i("debug", "info test line")
        VineLog.w("debug", "warning test line")
        VineLog.e("debug", "error test line", IllegalStateException("example"))
    }
}
