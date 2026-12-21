package com.hexadecinull.vineos.domain

import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.data.repository.AppPreferences
import javax.inject.Inject
import javax.inject.Singleton
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map

/** Whether the developer tools (terminal, developer options, debug settings) are shown. Debug builds always have them. */
@Singleton
class DeveloperMode @Inject constructor(private val prefs: AppPreferences) {
    val enabled: Flow<Boolean> = prefs.settings.map { BuildConfig.DEBUG || it.developerUnlocked }.distinctUntilChanged()

    suspend fun unlock() = prefs.update { it.copy(developerUnlocked = true) }

    suspend fun lock() = prefs.update { it.copy(developerUnlocked = false) }
}
