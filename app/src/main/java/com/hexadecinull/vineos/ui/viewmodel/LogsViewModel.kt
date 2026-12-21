package com.hexadecinull.vineos.ui.viewmodel

import android.content.Context
import android.content.Intent
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.LogLevel
import com.hexadecinull.vineos.data.repository.AppPreferences
import com.hexadecinull.vineos.ui.components.shareTextIntent
import com.hexadecinull.vineos.ui.debug.DiagnosticsBundle
import com.hexadecinull.vineos.util.LogEntry
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.lifecycle.HiltViewModel
import dagger.hilt.android.qualifiers.ApplicationContext
import javax.inject.Inject
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.flowOn
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** What the Logs screen shows: the lowest level, the selected tags, a text search and whether the list keeps only the matches. */
data class LogFilter(
    val level: LogLevel = LogLevel.VERBOSE,
    val tags: Set<String> = emptySet(),
    val query: String = "",
    val onlyMatches: Boolean = false,
)

/** The filtered entries, the positions in them that match the search, and how many entries exist before filtering. */
data class LogView(val entries: List<LogEntry> = emptyList(), val matches: List<Int> = emptyList(), val total: Int = 0)

/** Feeds the Logs screen from VineLog. Refreshes are throttled and filtering runs off the main thread. */
@HiltViewModel
class LogsViewModel @Inject constructor(
    @ApplicationContext private val context: Context,
    private val prefs: AppPreferences,
    private val bundle: DiagnosticsBundle,
) : ViewModel() {
    private val snapshot = MutableStateFlow(VineLog.snapshot())
    private val _filter = MutableStateFlow(LogFilter())
    private val _paused = MutableStateFlow(false)

    val filter: StateFlow<LogFilter> = _filter.asStateFlow()
    val paused: StateFlow<Boolean> = _paused.asStateFlow()

    val settings: StateFlow<AppSettings> = prefs.settings.stateIn(viewModelScope, SharingStarted.Eagerly, AppSettings())

    val tags: StateFlow<List<String>> = snapshot
        .map { all -> all.map { it.tag }.distinct().sorted() }
        .distinctUntilChanged()
        .flowOn(Dispatchers.Default)
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())

    val view: StateFlow<LogView> = combine(snapshot, _filter) { all, f -> buildView(all, f) }
        .flowOn(Dispatchers.Default)
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), LogView())

    init {
        viewModelScope.launch {
            VineLog.version.collect {
                if (!_paused.value) snapshot.value = VineLog.snapshot()
                delay(REFRESH_MS)
            }
        }
        viewModelScope.launch {
            prefs.settings.map { it.logBufferLines }.distinctUntilChanged().collect { VineLog.setCapacity(it) }
        }
    }

    fun setLevel(level: LogLevel) {
        _filter.value = _filter.value.copy(level = level)
    }

    fun toggleTag(tag: String) {
        val current = _filter.value.tags
        _filter.value = _filter.value.copy(tags = if (tag in current) current - tag else current + tag)
    }

    fun clearTags() {
        _filter.value = _filter.value.copy(tags = emptySet())
    }

    fun setQuery(query: String) {
        _filter.value = _filter.value.copy(query = query)
    }

    fun setOnlyMatches(value: Boolean) {
        _filter.value = _filter.value.copy(onlyMatches = value)
    }

    fun togglePause() {
        _paused.value = !_paused.value
        if (!_paused.value) snapshot.value = VineLog.snapshot()
    }

    fun clear() {
        VineLog.clear()
        snapshot.value = VineLog.snapshot()
    }

    fun setTimestamps(value: Boolean) {
        viewModelScope.launch { prefs.update { it.copy(logTimestamps = value) } }
    }

    fun setWrap(value: Boolean) {
        viewModelScope.launch { prefs.update { it.copy(logWrapLines = value) } }
    }

    fun setBufferLines(lines: Int) {
        val value = lines.coerceIn(VineLog.MIN_CAPACITY, VineLog.MAX_CAPACITY)
        VineLog.setCapacity(value)
        viewModelScope.launch { prefs.update { it.copy(logBufferLines = value) } }
    }

    suspend fun allText(): String = withContext(Dispatchers.Default) { VineLog.export(snapshot.value) }

    suspend fun visibleText(): String = withContext(Dispatchers.Default) { VineLog.export(view.value.entries) }

    suspend fun diagnosticText(): String = bundle.build()

    suspend fun shareIntent(name: String, text: String): Intent? = withContext(Dispatchers.IO) { shareTextIntent(context, name, text) }

    private fun buildView(all: List<LogEntry>, f: LogFilter): LogView {
        val base = all.filter { it.level.priority >= f.level.priority && (f.tags.isEmpty() || it.tag in f.tags) }
        val q = f.query
        if (q.isBlank()) return LogView(base, emptyList(), all.size)
        if (f.onlyMatches) {
            val hits = base.filter { it.message.contains(q, ignoreCase = true) || it.tag.contains(q, ignoreCase = true) }
            return LogView(hits, hits.indices.toList(), all.size)
        }
        val positions = base.indices.filter {
            base[it].message.contains(q, ignoreCase = true) || base[it].tag.contains(q, ignoreCase = true)
        }
        return LogView(base, positions, all.size)
    }

    private companion object {
        const val REFRESH_MS = 150L
    }
}
