package com.hexadecinull.vineos.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.OpenInNew
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Stop
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.VMStatus
import com.hexadecinull.vineos.domain.StorageSizing
import com.hexadecinull.vineos.helper.SnapshotInfo
import com.hexadecinull.vineos.ui.components.ExpandSection
import com.hexadecinull.vineos.ui.components.SectionLabel
import com.hexadecinull.vineos.ui.components.SettingsGroup
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.theme.color
import com.hexadecinull.vineos.ui.theme.labelRes
import com.hexadecinull.vineos.ui.viewmodel.InstanceDetailViewModel
import com.hexadecinull.vineos.ui.viewmodel.SnapshotsUiState
import java.text.DateFormat
import java.util.Date

/** One instance: actions, resources, snapshots and diagnostics. */
@Composable
fun InstanceDetailScreen(
    instanceId: String,
    onBack: () -> Unit,
    onLaunch: (String) -> Unit,
    onDeleted: () -> Unit,
    onSettings: (String) -> Unit,
    modifier: Modifier = Modifier,
    vm: InstanceDetailViewModel = hiltViewModel(),
) {
    val uiState by vm.uiState.collectAsStateWithLifecycle()
    val snapshots by vm.snapshots.collectAsStateWithLifecycle()
    val snackbarHost = remember { SnackbarHostState() }
    var showDiagnostics by remember { mutableStateOf(false) }
    var showDeleteConfirm by remember { mutableStateOf(false) }

    LaunchedEffect(instanceId) {
        vm.load(instanceId)
        vm.loadSnapshots()
    }
    LaunchedEffect(instanceId) { vm.observeSnapshotEvents() }
    LaunchedEffect(snapshots.message) {
        val message = snapshots.message ?: return@LaunchedEffect
        snackbarHost.showSnackbar(message)
        vm.clearSnapshotMessage()
    }

    VineScaffold(
        title = uiState.instance?.name ?: stringResource(R.string.instance_default_title),
        onBack = onBack,
        snackbarHostState = snackbarHost,
        modifier = modifier,
    ) { padding ->
        val instance = uiState.instance
        if (instance == null) {
            Box(Modifier.fillMaxSize().padding(padding), contentAlignment = Alignment.Center) { CircularProgressIndicator() }
            return@VineScaffold
        }

        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp),
        ) {
            Row(
                Modifier.padding(horizontal = 24.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(14.dp),
            ) {
                Text(instance.iconEmoji, style = MaterialTheme.typography.displaySmall)
                Column {
                    Text(instance.androidVersionDisplay, style = MaterialTheme.typography.titleMedium)
                    Text(
                        stringResource(instance.status.labelRes()),
                        style = MaterialTheme.typography.bodyMedium,
                        color = instance.status.color(),
                    )
                }
            }

            SettingsGroup {
                Column(Modifier.padding(horizontal = 20.dp, vertical = 12.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    DetailRow(stringResource(R.string.detail_ram), "${instance.ramMb} MB")
                    DetailRow(stringResource(R.string.detail_storage), StorageSizing.format(instance.storageMb))
                    DetailRow(
                        stringResource(R.string.detail_root),
                        stringResource(if (instance.isRooted) R.string.detail_enabled else R.string.detail_disabled),
                    )
                    DetailRow(stringResource(R.string.detail_created), DateFormat.getDateTimeInstance().format(Date(instance.createdAt)))
                    DetailRow(stringResource(R.string.detail_last_used), DateFormat.getDateTimeInstance().format(Date(instance.lastUsedAt)))
                }
            }

            Row(Modifier.padding(horizontal = 16.dp, vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                if (instance.status == VMStatus.STOPPED || instance.status == VMStatus.ERROR) {
                    Button(
                        onClick = {
                            vm.launch(instance)
                            onLaunch(instance.id)
                        },
                        modifier = Modifier.weight(1f),
                    ) {
                        Icon(Icons.Filled.PlayArrow, contentDescription = null, modifier = Modifier.size(18.dp))
                        Spacer(Modifier.width(8.dp))
                        Text(stringResource(R.string.action_launch))
                    }
                } else {
                    Button(
                        onClick = { onLaunch(instance.id) },
                        modifier = Modifier.weight(1f),
                    ) {
                        Icon(Icons.AutoMirrored.Filled.OpenInNew, contentDescription = null, modifier = Modifier.size(18.dp))
                        Spacer(Modifier.width(6.dp))
                        Text(stringResource(R.string.action_open))
                    }
                    OutlinedButton(onClick = { vm.stop(instance) }, modifier = Modifier.weight(1f)) {
                        Icon(Icons.Filled.Stop, contentDescription = null, modifier = Modifier.size(18.dp))
                        Spacer(Modifier.width(6.dp))
                        Text(stringResource(R.string.action_stop))
                    }
                }
                FilledTonalButton(onClick = { onSettings(instance.id) }, modifier = Modifier.weight(1f)) {
                    Icon(Icons.Filled.Tune, contentDescription = null, modifier = Modifier.size(18.dp))
                    Spacer(Modifier.width(8.dp))
                    Text(stringResource(R.string.instance_settings_title), maxLines = 1)
                }
                OutlinedButton(
                    onClick = { showDeleteConfirm = true },
                    enabled = instance.status == VMStatus.STOPPED,
                    colors = ButtonDefaults.outlinedButtonColors(contentColor = MaterialTheme.colorScheme.error),
                ) { Icon(Icons.Filled.Delete, contentDescription = stringResource(R.string.action_delete)) }
            }

            SectionLabel(stringResource(R.string.snapshots_title))
            SettingsGroup {
                Column(Modifier.padding(16.dp)) {
                    SnapshotsSection(
                        state = snapshots,
                        running = instance.status != VMStatus.STOPPED && instance.status != VMStatus.ERROR,
                        onCreate = vm::createSnapshot,
                        onRestore = vm::restoreSnapshot,
                        onDelete = vm::deleteSnapshot,
                    )
                }
            }

            TextButton(
                onClick = {
                    showDiagnostics = !showDiagnostics
                    if (showDiagnostics) vm.refreshDiagnostics()
                },
                modifier = Modifier.padding(horizontal = 12.dp),
            ) { Text(stringResource(if (showDiagnostics) R.string.diagnostics_hide else R.string.diagnostics_show)) }

            ExpandSection(visible = showDiagnostics) {
                Surface(
                    color = MaterialTheme.colorScheme.surfaceContainerLowest,
                    shape = RoundedCornerShape(20.dp),
                    modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp),
                ) {
                    SelectionContainer {
                        Text(
                            uiState.diagnostics.ifBlank { stringResource(R.string.diagnostics_empty) },
                            modifier = Modifier.padding(14.dp),
                            fontFamily = FontFamily.Monospace,
                            style = MaterialTheme.typography.bodySmall,
                        )
                    }
                }
            }
        }
    }

    val dialogInstance = uiState.instance
    if (showDeleteConfirm && dialogInstance != null) {
        AlertDialog(
            onDismissRequest = { showDeleteConfirm = false },
            title = { Text(stringResource(R.string.delete_title, dialogInstance.name)) },
            text = { Text(stringResource(R.string.delete_body)) },
            confirmButton = {
                TextButton(onClick = {
                    vm.delete(dialogInstance)
                    showDeleteConfirm = false
                    onDeleted()
                }) { Text(stringResource(R.string.action_delete), color = MaterialTheme.colorScheme.error) }
            },
            dismissButton = { TextButton(onClick = { showDeleteConfirm = false }) { Text(stringResource(R.string.action_cancel)) } },
        )
    }
}

@Composable
private fun DetailRow(label: String, value: String) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
        Text(label, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Text(value, fontWeight = FontWeight.Medium)
    }
}

@Composable
private fun SnapshotsSection(
    state: SnapshotsUiState,
    running: Boolean,
    onCreate: () -> Unit,
    onRestore: (String) -> Unit,
    onDelete: (String) -> Unit,
) {
    var pendingRestore by remember { mutableStateOf<String?>(null) }
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.snapshots_hint_title), style = MaterialTheme.typography.titleSmall, modifier = Modifier.weight(1f))
            OutlinedButton(onClick = onCreate, enabled = state.busy == null) { Text(stringResource(R.string.snapshots_create)) }
        }
        if (state.busy != null) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                CircularProgressIndicator(Modifier.size(16.dp), strokeWidth = 2.dp)
                Text(state.busy, style = MaterialTheme.typography.bodySmall)
            }
        }
        if (state.items.isEmpty()) {
            Text(
                stringResource(R.string.snapshots_empty),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        state.items.forEach { item ->
            SnapshotRow(
                item = item,
                canRestore = !running && state.busy == null,
                onRestore = { pendingRestore = item.name },
                onDelete = { onDelete(item.name) },
            )
        }
    }

    pendingRestore?.let { name ->
        AlertDialog(
            onDismissRequest = { pendingRestore = null },
            title = { Text(stringResource(R.string.snapshots_restore_title, name)) },
            text = { Text(stringResource(R.string.snapshots_restore_body)) },
            confirmButton = {
                TextButton(onClick = {
                    onRestore(name)
                    pendingRestore = null
                }) { Text(stringResource(R.string.snapshots_restore)) }
            },
            dismissButton = { TextButton(onClick = { pendingRestore = null }) { Text(stringResource(R.string.action_cancel)) } },
        )
    }
}

@Composable
private fun SnapshotRow(item: SnapshotInfo, canRestore: Boolean, onRestore: () -> Unit, onDelete: () -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Text(item.name, style = MaterialTheme.typography.bodyMedium)
            Text(
                stringResource(
                    R.string.snapshots_row_detail,
                    StorageSizing.format((item.usedBytes / (1024 * 1024)).toInt().coerceAtLeast(1)),
                    DateFormat.getDateTimeInstance().format(Date(item.createdAtSec * 1000)),
                ),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        TextButton(onClick = onRestore, enabled = canRestore) { Text(stringResource(R.string.snapshots_restore)) }
        IconButton(onClick = onDelete) { Icon(Icons.Filled.Delete, contentDescription = stringResource(R.string.snapshots_delete)) }
    }
}
