package com.hexadecinull.vineos.ui.whatsnew

import android.content.Context
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.data.repository.AppPreferences
import dagger.hilt.android.lifecycle.HiltViewModel
import dagger.hilt.android.qualifiers.ApplicationContext
import java.util.Locale
import javax.inject.Inject
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Loads the bundled release notes and tracks whether the person has opened them for this version. */
@HiltViewModel
class WhatsNewViewModel @Inject constructor(@ApplicationContext private val context: Context, private val prefs: AppPreferences,) :
    ViewModel() {
    val unseen: StateFlow<Boolean> = prefs.settings
        .map { it.whatsNewSeenCode < BuildConfig.VERSION_CODE }
        .stateIn(viewModelScope, SharingStarted.Eagerly, false)

    private val _releases = MutableStateFlow<List<ReleaseNotes>?>(null)
    val releases: StateFlow<List<ReleaseNotes>?> = _releases.asStateFlow()

    init {
        viewModelScope.launch { _releases.value = withContext(Dispatchers.IO) { load() } }
    }

    fun markSeen() {
        viewModelScope.launch { prefs.update { it.copy(whatsNewSeenCode = BuildConfig.VERSION_CODE) } }
    }

    private fun load(): List<ReleaseNotes> {
        for (name in listOf("whatsnew/" + Locale.getDefault().language + ".md", "whatsnew/en.md")) {
            val text = runCatching { context.assets.open(name).bufferedReader().use { it.readText() } }.getOrNull() ?: continue
            return ReleaseNotesParser.parse(text)
        }
        return emptyList()
    }
}
