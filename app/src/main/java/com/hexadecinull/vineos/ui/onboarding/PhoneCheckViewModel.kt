package com.hexadecinull.vineos.ui.onboarding

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.engine.banyan.BanyanEngine
import dagger.hilt.android.lifecycle.HiltViewModel
import javax.inject.Inject
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

data class BanyanSummaryView(
    val ready: Boolean,
    val backendLabel: String,
    val hypervisor: String,
    val socLabel: String,
    val problem: String? = null,
)

sealed interface PhoneCheck {
    data object Running : PhoneCheck

    data class Done(val summary: BanyanSummaryView) : PhoneCheck

    data object Failed : PhoneCheck
}

/** Runs the single Banyan Engine summary for the last onboarding page. */
@HiltViewModel
class PhoneCheckViewModel @Inject constructor(private val banyan: BanyanEngine) : ViewModel() {
    private val _state = MutableStateFlow<PhoneCheck>(PhoneCheck.Running)
    val state: StateFlow<PhoneCheck> = _state.asStateFlow()

    init {
        check()
    }

    fun check() {
        _state.value = PhoneCheck.Running
        viewModelScope.launch {
            val summary = withContext(Dispatchers.IO) {
                runCatching {
                    val s = banyan.summary()
                    BanyanSummaryView(
                        ready = true,
                        backendLabel = "Banyan Engine (Rootless)",
                        hypervisor = "Not needed (host GPU: ${s.gpuTier})",
                        socLabel = "${s.primaryAbi} • ${s.cpuCount} cores • ${s.ramMb} MB",
                    )
                }.getOrNull()
            }
            _state.value = if (summary != null) PhoneCheck.Done(summary) else PhoneCheck.Failed
        }
    }
}
