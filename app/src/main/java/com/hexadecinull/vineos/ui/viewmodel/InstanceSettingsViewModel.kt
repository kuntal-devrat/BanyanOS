package com.hexadecinull.vineos.ui.viewmodel

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.data.models.DeviceSpoof
import com.hexadecinull.vineos.data.models.InstanceSettings
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.data.models.settings
import com.hexadecinull.vineos.data.repository.InstanceRepository
import dagger.hilt.android.lifecycle.HiltViewModel
import javax.inject.Inject
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

/** Edits the per instance settings. Each change is saved at once. */
@HiltViewModel
class InstanceSettingsViewModel @Inject constructor(private val repo: InstanceRepository) : ViewModel() {
    private val _instance = MutableStateFlow<VMInstance?>(null)
    val instance: StateFlow<VMInstance?> = _instance.asStateFlow()

    private val _settings = MutableStateFlow(InstanceSettings())
    val settings: StateFlow<InstanceSettings> = _settings.asStateFlow()

    private var loadedId: String? = null

    fun load(id: String) {
        if (loadedId == id) return
        loadedId = id
        viewModelScope.launch {
            val loaded = repo.getById(id)
            _instance.value = loaded
            _settings.value = loaded?.settings() ?: InstanceSettings()
        }
    }

    fun update(transform: (InstanceSettings) -> InstanceSettings) {
        val id = loadedId ?: return
        val next = transform(_settings.value)
        _settings.value = next
        viewModelScope.launch { repo.updateSettings(id, next) }
    }

    fun updateSpoof(transform: (DeviceSpoof) -> DeviceSpoof) = update { it.copy(spoof = transform(it.spoof)) }

    fun updateBasics(name: String, emoji: String, ramMb: Int, cpuCores: Int) {
        val id = loadedId ?: return
        _instance.value = _instance.value?.copy(name = name, iconEmoji = emoji, ramMb = ramMb, cpuCores = cpuCores)
        viewModelScope.launch { repo.updateBasics(id, name.trim().ifBlank { "BanyanOS" }, emoji, ramMb, cpuCores) }
    }
}
