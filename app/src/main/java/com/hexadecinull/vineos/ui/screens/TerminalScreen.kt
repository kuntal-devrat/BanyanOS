package com.hexadecinull.vineos.ui.screens

import android.content.Intent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ArrowUpward
import androidx.compose.material.icons.filled.ContentCopy
import androidx.compose.material.icons.filled.DeleteSweep
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Share
import androidx.compose.material.icons.filled.Stop
import androidx.compose.material3.AssistChip
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.components.shareTextIntent
import com.hexadecinull.vineos.ui.viewmodel.LineKind
import com.hexadecinull.vineos.ui.viewmodel.TerminalTarget
import com.hexadecinull.vineos.ui.viewmodel.TerminalViewModel
import com.hexadecinull.vineos.util.copyToClipboard

private val appCommands = listOf("id", "uname -a", "getprop ro.product.model", "ls /sdcard", "cat /proc/version")
private val hostCommands = listOf(
    "id",
    "getenforce",
    "ls -l /dev/binder /dev/ashmem",
    "cat /proc/filesystems",
    "cat /proc/sys/fs/binfmt_misc/status",
    "ls /proc/sys/fs/binfmt_misc",
)
private val guestCommands = listOf(
    "getprop ro.product.model",
    "getprop ro.boot.vine.gpu",
    "getprop ro.boot.vine.ashmem",
    "ps -A",
    "logcat -d -t 60",
    "pm list packages",
)

/** The in app terminal for the app, the host and a running guest. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TerminalScreen(onBack: () -> Unit, modifier: Modifier = Modifier) {
    val vm: TerminalViewModel = hiltViewModel()
    val context = LocalContext.current
    val lines by vm.lines.collectAsStateWithLifecycle()
    val running by vm.running.collectAsStateWithLifecycle()
    val target by vm.target.collectAsStateWithLifecycle()
    val instances by vm.instances.collectAsStateWithLifecycle()
    val instanceId by vm.instanceId.collectAsStateWithLifecycle()
    var input by remember { mutableStateOf("") }
    val listState = rememberLazyListState()

    LaunchedEffect(lines.size) {
        if (lines.isNotEmpty()) listState.scrollToItem(lines.lastIndex)
    }

    fun submit() {
        if (input.isBlank()) return
        vm.run(input)
        input = ""
    }

    VineScaffold(
        title = stringResource(R.string.settings_terminal),
        onBack = onBack,
        modifier = modifier,
        actions = {
            IconButton(onClick = { copyToClipboard(context, "BanyanOS terminal", vm.transcript()) }) {
                Icon(Icons.Filled.ContentCopy, contentDescription = stringResource(R.string.action_copy))
            }
            IconButton(onClick = {
                shareTextIntent(context, "terminal.txt", vm.transcript())?.let { intent ->
                    context.startActivity(Intent.createChooser(intent, null))
                }
            }) { Icon(Icons.Filled.Share, contentDescription = stringResource(R.string.action_share)) }
            IconButton(onClick = { vm.clear() }) {
                Icon(Icons.Filled.DeleteSweep, contentDescription = stringResource(R.string.action_clear))
            }
        },
    ) { padding ->
        Column(
            Modifier
                .padding(padding)
                .fillMaxSize()
                .imePadding()
                .navigationBarsPadding(),
        ) {
            SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 4.dp)) {
                TerminalTarget.entries.forEachIndexed { index, t ->
                    SegmentedButton(
                        selected = target == t,
                        onClick = { vm.selectTarget(t) },
                        shape = SegmentedButtonDefaults.itemShape(index, TerminalTarget.entries.size),
                    ) {
                        Text(
                            when (t) {
                                TerminalTarget.APP -> stringResource(R.string.terminal_target_app)
                                TerminalTarget.HOST -> stringResource(R.string.terminal_target_host)
                                TerminalTarget.GUEST -> stringResource(R.string.terminal_target_guest)
                            },
                            maxLines = 1,
                        )
                    }
                }
            }
            Text(
                when (target) {
                    TerminalTarget.APP -> stringResource(R.string.terminal_hint_app)
                    TerminalTarget.HOST -> stringResource(R.string.terminal_hint_host)
                    TerminalTarget.GUEST -> stringResource(R.string.terminal_hint_guest)
                },
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 20.dp, vertical = 2.dp),
            )
            AnimatedVisibility(visible = target == TerminalTarget.GUEST) {
                LazyRow(Modifier.padding(horizontal = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    items(instances, key = { it.id }) { instance ->
                        val up = vm.isInstanceUp(instance.id)
                        FilterChip(
                            selected = instanceId == instance.id,
                            onClick = { vm.selectInstance(instance.id) },
                            label = { Text(instance.name) },
                            enabled = up,
                        )
                    }
                }
            }
            Surface(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .padding(horizontal = 12.dp, vertical = 6.dp),
                shape = RoundedCornerShape(20.dp),
                color = MaterialTheme.colorScheme.surfaceContainerLowest,
            ) {
                if (lines.isEmpty()) {
                    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                        Text(
                            stringResource(R.string.terminal_empty),
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            style = MaterialTheme.typography.bodyMedium,
                        )
                    }
                } else {
                    SelectionContainer {
                        LazyColumn(state = listState, modifier = Modifier.fillMaxSize().padding(12.dp)) {
                            items(lines.size) { index ->
                                val line = lines[index]
                                val color = when (line.kind) {
                                    LineKind.INPUT -> MaterialTheme.colorScheme.primary
                                    LineKind.ERROR -> MaterialTheme.colorScheme.error
                                    LineKind.INFO -> MaterialTheme.colorScheme.onSurfaceVariant
                                    LineKind.OUTPUT -> MaterialTheme.colorScheme.onSurface
                                }
                                Text(
                                    text = if (line.kind == LineKind.INPUT) "$ " + line.text else line.text,
                                    color = color,
                                    style = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 12.sp, lineHeight = 16.sp),
                                )
                            }
                        }
                    }
                }
            }
            LazyRow(Modifier.padding(horizontal = 12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                val quick = when (target) {
                    TerminalTarget.APP -> appCommands
                    TerminalTarget.HOST -> hostCommands
                    TerminalTarget.GUEST -> guestCommands
                }
                items(quick) { command ->
                    AssistChip(
                        onClick = { input = command },
                        label = { Text(command, fontFamily = FontFamily.Monospace, fontSize = 12.sp, maxLines = 1) },
                    )
                }
            }
            Row(
                Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 12.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                OutlinedTextField(
                    value = input,
                    onValueChange = { input = it },
                    modifier = Modifier.weight(1f),
                    placeholder = { Text(stringResource(R.string.terminal_prompt)) },
                    textStyle = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 14.sp),
                    singleLine = true,
                    shape = RoundedCornerShape(24.dp),
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
                    keyboardActions = KeyboardActions(onSend = { submit() }),
                    trailingIcon = {
                        IconButton(onClick = { vm.previousCommand()?.let { input = it } }) {
                            Icon(Icons.Filled.ArrowUpward, contentDescription = stringResource(R.string.terminal_history))
                        }
                    },
                )
                FilledIconButton(onClick = { if (running) vm.cancel() else submit() }) {
                    Icon(
                        if (running) Icons.Filled.Stop else Icons.Filled.PlayArrow,
                        contentDescription = stringResource(if (running) R.string.action_stop else R.string.terminal_run),
                    )
                }
            }
        }
    }
}
