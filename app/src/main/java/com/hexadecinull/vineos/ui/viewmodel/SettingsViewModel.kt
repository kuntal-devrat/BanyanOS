package com.hexadecinull.vineos.ui.viewmodel

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.DebugSettings
import com.hexadecinull.vineos.data.repository.AppPreferences
import com.hexadecinull.vineos.domain.DeveloperMode
import dagger.hilt.android.lifecycle.HiltViewModel
import javax.inject.Inject
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch

/** Exposes the app settings and writes changes back through AppPreferences. */
@HiltViewModel
class SettingsViewModel @Inject constructor(private val prefs: AppPreferences, private val developerMode: DeveloperMode,) : ViewModel() {
    val settings: StateFlow<AppSettings?> = prefs.settings
        .map<AppSettings, AppSettings?> { it }
        .stateIn(viewModelScope, SharingStarted.Eagerly, null)

    val debugSettings: StateFlow<DebugSettings> =
        prefs.debugSettings.stateIn(viewModelScope, SharingStarted.Eagerly, DebugSettings())

    val developerEnabled: StateFlow<Boolean> =
        developerMode.enabled.stateIn(viewModelScope, SharingStarted.Eagerly, BuildConfig.DEBUG)

    fun turnOffDeveloper() {
        viewModelScope.launch { developerMode.lock() }
    }

    fun update(transform: (AppSettings) -> AppSettings) {
        viewModelScope.launch { prefs.update(transform) }
    }

    fun updateDebug(transform: (DebugSettings) -> DebugSettings) {
        viewModelScope.launch { prefs.updateDebug(transform) }
    }
}
