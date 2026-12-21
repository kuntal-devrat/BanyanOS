package com.hexadecinull.vineos.ui.viewmodel

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.domain.VineVMManager
import com.hexadecinull.vineos.engine.banyan.BanyanDeviceSummary
import com.hexadecinull.vineos.engine.banyan.BanyanEngine
import dagger.hilt.android.lifecycle.HiltViewModel
import javax.inject.Inject
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Single rootless Banyan Engine status for settings screens. */
@HiltViewModel
class EngineViewModel @Inject constructor(
    private val vm: VineVMManager,
    private val banyan: BanyanEngine,
) : ViewModel() {
    val activeMode: StateFlow<VineVMManager.ActiveMode> = vm.activeMode

    private val _summary = MutableStateFlow<BanyanDeviceSummary?>(null)
    val summary: StateFlow<BanyanDeviceSummary?> = _summary.asStateFlow()

    private val _report = MutableStateFlow<String?>(null)
    val report: StateFlow<String?> = _report.asStateFlow()

    init {
        refresh()
    }

    fun refresh() {
        viewModelScope.launch {
            _summary.value = withContext(Dispatchers.IO) { banyan.summary() }
        }
    }

    fun buildReport() {
        viewModelScope.launch {
            _report.value = withContext(Dispatchers.IO) { banyan.diagnosticReport() }
        }
    }

    fun clearReport() {
        _report.value = null
    }
}
