package com.hexadecinull.vineos.ui.viewmodel

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.domain.VineVMManager
import com.hexadecinull.vineos.engine.banyan.BanyanEngine
import dagger.hilt.android.lifecycle.HiltViewModel
import javax.inject.Inject
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

data class EngineCheck(val name: String, val ok: Boolean, val detail: String)

data class SelfTestState(val running: Boolean = false, val results: List<EngineCheck>? = null)

data class GrantUiState(
    val granted: Boolean = true,
    val missing: List<String> = emptyList(),
    val running: Boolean = false,
    val message: String? = null,
)

@HiltViewModel
class DeveloperViewModel @Inject constructor(
    private val vm: VineVMManager,
    private val banyan: BanyanEngine,
) : ViewModel() {
    private val _test = MutableStateFlow(SelfTestState())
    val test: StateFlow<SelfTestState> = _test.asStateFlow()

    private val _grant = MutableStateFlow(GrantUiState(message = "Banyan Engine requires no special permissions."))
    val grant: StateFlow<GrantUiState> = _grant.asStateFlow()

    val adbCommands: List<String> = emptyList()

    fun loadRecommendation() = Unit

    fun runSelfTest() {
        if (_test.value.running) return
        _test.value = SelfTestState(running = true)
        viewModelScope.launch {
            val results = try {
                val s = banyan.summary()
                val probeState = banyan.userlandProbe.run()
                listOf(
                    EngineCheck("Banyan Core ABI", s.primaryAbi.isNotBlank(), "${s.primaryAbi} (32-bit HW: ${s.supports32BitHardware})"),
                    EngineCheck("GPU Auto-Router", true, "${s.gpuName} -> ${s.gpuTier}"),
                    EngineCheck("Seccomp Gate Probe", s.hasSeccompProbe, probeState.toString()),
                    EngineCheck("User-Space ELF Loader", s.hasElfLoader, if (s.hasElfLoader) "libvine_urun.so ready" else "Missing"),
                    EngineCheck("PRoot Fallback", s.hasProot, if (s.hasProot) "libproot.so ready" else "Missing"),
                    EngineCheck("Legacy ISO Tile", s.hasLegacyQemu, if (s.hasLegacyQemu) "libqemu_system_i386.so ready" else "Not installed"),
                )
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                listOf(EngineCheck("Self test", false, e.message ?: e.javaClass.simpleName))
            }
            _test.value = SelfTestState(results = results)
        }
    }

    fun clearSelfTest() {
        _test.value = SelfTestState()
    }

    fun refreshGrant() = Unit

    fun grantNow() = Unit

    suspend fun deviceReport(): String = vm.deviceReport()
}
