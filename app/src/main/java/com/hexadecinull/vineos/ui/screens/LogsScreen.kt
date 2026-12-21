package com.hexadecinull.vineos.ui.screens

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ArrowDownward
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.KeyboardArrowUp
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SmallFloatingActionButton
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.nestedscroll.NestedScrollConnection
import androidx.compose.ui.input.nestedscroll.NestedScrollSource
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.LogLevel
import com.hexadecinull.vineos.ui.components.BoxAnimatedVisibility
import com.hexadecinull.vineos.ui.components.LogLine
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.components.launchShare
import com.hexadecinull.vineos.ui.viewmodel.LogsViewModel
import com.hexadecinull.vineos.util.LogEntry
import com.hexadecinull.vineos.util.copyToClipboard
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.launch

private val STANDARD_SOURCES = listOf("app", "engine", "avf", "crosvm", "link", "guest", "helper")
private val BUFFER_CHOICES = listOf(1000, 3000, 6000, 10000, 20000)

/** The in app log with level and source filters, search, pause and follow, copy, share and save. */
@Composable
fun LogsScreen(onBack: () -> Unit, modifier: Modifier = Modifier) {
    val vm: LogsViewModel = hiltViewModel()
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val view by vm.view.collectAsStateWithLifecycle()
    val filter by vm.filter.collectAsStateWithLifecycle()
    val tags by vm.tags.collectAsStateWithLifecycle()
    val paused by vm.paused.collectAsStateWithLifecycle()
    val settings by vm.settings.collectAsStateWithLifecycle()
    val snackbar = remember { SnackbarHostState() }
    val listState = rememberLazyListState()
    var menu by remember { mutableStateOf(false) }
    var searching by remember { mutableStateOf(false) }
    var options by remember { mutableStateOf(false) }
    var follow by remember { mutableStateOf(true) }
    var matchPos by remember { mutableIntStateOf(0) }
    var pendingText by remember { mutableStateOf("") }
    val savedMessage = stringResource(R.string.logs_saved)
    val failedMessage = stringResource(R.string.logs_save_failed)
    val copiedMessage = stringResource(R.string.dev_copied)

    val saveLauncher = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("text/plain")) { uri ->
        if (uri != null) {
            val ok = runCatching {
                context.contentResolver.openOutputStream(uri)?.use { it.write(pendingText.toByteArray()) } != null
            }.getOrDefault(false)
            scope.launch { snackbar.showMessage(if (ok) savedMessage else failedMessage) }
        }
    }

    fun save(name: String, text: String) {
        pendingText = text
        saveLauncher.launch(name)
    }

    fun share(name: String, text: String) {
        scope.launch { vm.shareIntent(name, text)?.let { launchShare(context, it) } }
    }

    val copyLine: (LogEntry) -> Unit = remember(context, scope, snackbar, copiedMessage) {
        { entry ->
            copyToClipboard(context, "BanyanOS log", entry.format())
            scope.launch { snackbar.showMessage(copiedMessage) }
        }
    }

    val query = filter.query.takeIf { it.isNotBlank() }.orEmpty()
    val matches = view.matches
    val shownPos = if (matches.isEmpty()) -1 else matchPos.coerceIn(0, matches.lastIndex)
    val currentIndex = if (shownPos < 0) -1 else matches[shownPos]

    fun jumpTo(position: Int) {
        if (matches.isEmpty()) return
        val next = ((position % matches.size) + matches.size) % matches.size
        matchPos = next
        follow = false
        scope.launch { listState.animateScrollToItem(matches[next]) }
    }

    val lastId = view.entries.lastOrNull()?.id
    LaunchedEffect(lastId, follow, paused) {
        if (follow && !paused && view.entries.isNotEmpty()) listState.scrollToItem(view.entries.lastIndex)
    }
    LaunchedEffect(listState) {
        snapshotFlow { listState.canScrollForward }.collect { if (!it) follow = true }
    }
    LaunchedEffect(query) { matchPos = view.matches.lastIndex.coerceAtLeast(0) }
    val userScroll = remember {
        object : NestedScrollConnection {
            override fun onPreScroll(available: Offset, source: NestedScrollSource): Offset {
                if (source == NestedScrollSource.UserInput && available.y > 0f) follow = false
                return Offset.Zero
            }
        }
    }

    val stamp = remember { SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US) }
    VineScaffold(
        title = stringResource(R.string.settings_logs),
        onBack = onBack,
        snackbarHostState = snackbar,
        modifier = modifier,
        actions = {
            IconButton(onClick = { searching = !searching }) {
                Icon(Icons.Filled.Search, contentDescription = stringResource(R.string.action_search))
            }
            IconButton(onClick = { vm.togglePause() }) {
                Icon(
                    if (paused) Icons.Filled.PlayArrow else Icons.Filled.Pause,
                    contentDescription = stringResource(if (paused) R.string.logs_resume else R.string.logs_pause),
                )
            }
            Box {
                IconButton(onClick = { menu = true }) {
                    Icon(Icons.Filled.MoreVert, contentDescription = stringResource(R.string.action_more))
                }
                DropdownMenu(expanded = menu, onDismissRequest = { menu = false }) {
                    DropdownMenuItem(text = { Text(stringResource(R.string.logs_copy_visible)) }, onClick = {
                        menu = false
                        scope.launch {
                            copyToClipboard(context, "BanyanOS log", vm.visibleText())
                            snackbar.showMessage(copiedMessage)
                        }
                    })
                    DropdownMenuItem(text = { Text(stringResource(R.string.logs_share_visible)) }, onClick = {
                        menu = false
                        scope.launch { share("vineos-filtered.log", vm.visibleText()) }
                    })
                    DropdownMenuItem(text = { Text(stringResource(R.string.logs_save_visible)) }, onClick = {
                        menu = false
                        scope.launch { save("vineos-filtered-${stamp.format(Date())}.log", vm.visibleText()) }
                    })
                    DropdownMenuItem(text = { Text(stringResource(R.string.logs_save_all)) }, onClick = {
                        menu = false
                        scope.launch { save("vineos-all-${stamp.format(Date())}.log", vm.allText()) }
                    })
                    DropdownMenuItem(text = { Text(stringResource(R.string.logs_share_diagnostic)) }, onClick = {
                        menu = false
                        scope.launch { share("vineos-diagnostic.txt", vm.diagnosticText()) }
                    })
                    DropdownMenuItem(text = { Text(stringResource(R.string.logs_save_diagnostic)) }, onClick = {
                        menu = false
                        scope.launch { save("vineos-diagnostic-${stamp.format(Date())}.txt", vm.diagnosticText()) }
                    })
                    DropdownMenuItem(text = { Text(stringResource(R.string.logs_options)) }, onClick = {
                        menu = false
                        options = true
                    })
                    DropdownMenuItem(text = { Text(stringResource(R.string.logs_clear)) }, onClick = {
                        menu = false
                        vm.clear()
                    })
                }
            }
        },
    ) { padding ->
        Column(Modifier.padding(padding).fillMaxSize().navigationBarsPadding()) {
            AnimatedVisibility(visible = searching) {
                Column {
                    OutlinedTextField(
                        value = filter.query,
                        onValueChange = vm::setQuery,
                        modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 4.dp),
                        placeholder = { Text(stringResource(R.string.logs_search_hint)) },
                        singleLine = true,
                        shape = RoundedCornerShape(24.dp),
                    )
                    Row(
                        Modifier.fillMaxWidth().padding(horizontal = 16.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(4.dp),
                    ) {
                        FilterChip(
                            selected = filter.onlyMatches,
                            onClick = { vm.setOnlyMatches(!filter.onlyMatches) },
                            label = { Text(stringResource(R.string.logs_only_matches)) },
                        )
                        Text(
                            text = when {
                                query.isEmpty() -> ""
                                matches.isEmpty() -> stringResource(R.string.logs_no_matches)
                                else -> stringResource(R.string.logs_match_position, shownPos + 1, matches.size)
                            },
                            style = MaterialTheme.typography.labelMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.weight(1f).padding(start = 8.dp),
                        )
                        IconButton(onClick = { jumpTo(shownPos - 1) }, enabled = matches.isNotEmpty()) {
                            Icon(Icons.Filled.KeyboardArrowUp, contentDescription = stringResource(R.string.logs_previous_match))
                        }
                        IconButton(onClick = { jumpTo(shownPos + 1) }, enabled = matches.isNotEmpty()) {
                            Icon(Icons.Filled.KeyboardArrowDown, contentDescription = stringResource(R.string.logs_next_match))
                        }
                    }
                }
            }
            LazyRow(Modifier.padding(horizontal = 12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                items(LogLevel.entries) { level ->
                    FilterChip(
                        selected = filter.level == level,
                        onClick = { vm.setLevel(level) },
                        label = { Text(stringResource(levelLabel(level))) },
                    )
                }
            }
            LazyRow(Modifier.padding(horizontal = 12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                item {
                    FilterChip(
                        selected = filter.tags.isEmpty(),
                        onClick = { vm.clearTags() },
                        label = { Text(stringResource(R.string.logs_source_all)) },
                    )
                }
                items(STANDARD_SOURCES + tags.filter { it !in STANDARD_SOURCES }) { tag ->
                    FilterChip(selected = tag in filter.tags, onClick = { vm.toggleTag(tag) }, label = { Text(tag) })
                }
            }
            Text(
                text = stringResource(R.string.logs_count, view.entries.size, view.total) +
                    if (paused) " · " + stringResource(R.string.logs_paused_note) else "",
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 20.dp, vertical = 4.dp),
            )
            Box(Modifier.weight(1f).fillMaxWidth().padding(horizontal = 12.dp, vertical = 4.dp).nestedScroll(userScroll)) {
                Surface(
                    Modifier.fillMaxSize(),
                    shape = RoundedCornerShape(20.dp),
                    color = MaterialTheme.colorScheme.surfaceContainerLowest,
                ) {
                    if (view.entries.isEmpty()) {
                        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                            Text(stringResource(R.string.logs_empty), color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                    } else {
                        val sideScroll = rememberScrollState()
                        val columnModifier = if (settings.logWrapLines) {
                            Modifier.fillMaxSize()
                        } else {
                            Modifier.fillMaxSize().horizontalScroll(
                                sideScroll
                            )
                        }
                        SelectionContainer {
                            LazyColumn(
                                state = listState,
                                modifier = columnModifier,
                                contentPadding = PaddingValues(horizontal = 10.dp, vertical = 8.dp),
                            ) {
                                itemsIndexed(view.entries, key = { _, entry -> entry.id }) { index, entry ->
                                    LogLine(
                                        entry = entry,
                                        query = query,
                                        timestamps = settings.logTimestamps,
                                        wrap = settings.logWrapLines,
                                        current = index == currentIndex,
                                        onClick = copyLine,
                                    )
                                }
                            }
                        }
                    }
                }
                BoxAnimatedVisibility(
                    visible = !follow && view.entries.isNotEmpty(),
                    modifier = Modifier.align(Alignment.BottomEnd).padding(16.dp),
                ) {
                    SmallFloatingActionButton(onClick = {
                        follow = true
                        scope.launch { if (view.entries.isNotEmpty()) listState.scrollToItem(view.entries.lastIndex) }
                    }) {
                        Icon(Icons.Filled.ArrowDownward, contentDescription = stringResource(R.string.logs_follow))
                    }
                }
            }
        }
    }

    if (options) {
        AlertDialog(
            onDismissRequest = { options = false },
            title = { Text(stringResource(R.string.logs_options)) },
            text = {
                Column {
                    OptionSwitch(stringResource(R.string.logs_option_timestamps), settings.logTimestamps) { vm.setTimestamps(it) }
                    OptionSwitch(stringResource(R.string.logs_option_wrap), settings.logWrapLines) { vm.setWrap(it) }
                    Text(
                        stringResource(R.string.logs_option_buffer),
                        style = MaterialTheme.typography.labelLarge,
                        modifier = Modifier.padding(top = 12.dp, bottom = 4.dp),
                    )
                    LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        items(BUFFER_CHOICES) { lines ->
                            FilterChip(
                                selected = settings.logBufferLines == lines,
                                onClick = { vm.setBufferLines(lines) },
                                label = { Text(stringResource(R.string.logs_buffer_lines, lines)) },
                            )
                        }
                    }
                }
            },
            confirmButton = { TextButton(onClick = { options = false }) { Text(stringResource(R.string.action_close)) } },
        )
    }
}

@Composable
private fun OptionSwitch(label: String, checked: Boolean, onChange: (Boolean) -> Unit) {
    Row(
        Modifier.fillMaxWidth().toggleable(value = checked, role = Role.Switch, onValueChange = onChange).padding(vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(label, Modifier.weight(1f))
        Switch(checked = checked, onCheckedChange = null)
    }
}

private fun levelLabel(level: LogLevel): Int = when (level) {
    LogLevel.VERBOSE -> R.string.logs_level_verbose
    LogLevel.DEBUG -> R.string.logs_level_debug
    LogLevel.INFO -> R.string.logs_level_info
    LogLevel.WARN -> R.string.logs_level_warn
    LogLevel.ERROR -> R.string.logs_level_error
}

private suspend fun SnackbarHostState.showMessage(text: String) {
    currentSnackbarData?.dismiss()
    showSnackbar(text)
}
