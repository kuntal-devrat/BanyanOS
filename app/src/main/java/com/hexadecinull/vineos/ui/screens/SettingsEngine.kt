package com.hexadecinull.vineos.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.BatterySaver
import androidx.compose.material.icons.filled.Description
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.ui.components.SectionLabel
import com.hexadecinull.vineos.ui.components.SettingsDivider
import com.hexadecinull.vineos.ui.components.SettingsGroup
import com.hexadecinull.vineos.ui.components.SettingsRow
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.theme.staggeredEntrance
import com.hexadecinull.vineos.ui.viewmodel.EngineViewModel

/** Single rootless Banyan Engine settings screen. */
@Composable
fun EngineSettingsScreen(
    settings: AppSettings,
    update: SettingsUpdate,
    onBack: () -> Unit,
    modifier: Modifier = Modifier,
    vm: EngineViewModel = hiltViewModel(),
) {
    val summary by vm.summary.collectAsStateWithLifecycle()
    val report by vm.report.collectAsStateWithLifecycle()
    LaunchedEffect(Unit) { vm.refresh() }

    VineScaffold(title = "Banyan Engine", onBack = onBack, modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp),
        ) {
            SectionLabel("Single rootless engine")
            SettingsGroup(Modifier.staggeredEntrance(0)) {
                Surface(color = MaterialTheme.colorScheme.secondaryContainer, modifier = Modifier.fillMaxWidth()) {
                    Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Text(
                            "Banyan Engine (Rootless)",
                            style = MaterialTheme.typography.titleMedium,
                            color = MaterialTheme.colorScheme.onSecondaryContainer,
                        )
                        Text(
                            "No root, Shizuku, AVF, or KVM needed. Uses in-process seccomp trapping, VFS isolation, host Vulkan routing, and on-demand translation tiles per OS profile.",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSecondaryContainer,
                        )
                    }
                }
            }

            summary?.let { s ->
                SectionLabel("Detected hardware")
                SettingsGroup(Modifier.staggeredEntrance(1)) {
                    InfoRow("CPU & ABI", "${s.primaryAbi} • ${s.cpuCount} cores (${s.bigCores} perf)")
                    SettingsDivider()
                    InfoRow("32-bit HW", if (s.supports32BitHardware) "Native AArch32" else "ARM64-only (uses JIT tile)")
                    SettingsDivider()
                    InfoRow("RAM", "${s.ramMb} MB")
                    SettingsDivider()
                    InfoRow("GPU Auto-Router", "${s.gpuName} (${s.gpuTier})")
                    SettingsDivider()
                    InfoRow("Installed tiles", "${s.tilesBytesUsed / (1024L * 1024L)} MB")
                }

                SectionLabel("Bundled core")
                SettingsGroup(Modifier.staggeredEntrance(2)) {
                    InfoRow("Seccomp Gate Probe", if (s.hasSeccompProbe) "Ready" else "Missing")
                    SettingsDivider()
                    InfoRow("ELF Loader", if (s.hasElfLoader) "Ready" else "Missing")
                    SettingsDivider()
                    InfoRow("PRoot Fallback", if (s.hasProot) "Ready" else "Missing")
                    SettingsDivider()
                    InfoRow("Legacy ISO Tile", if (s.hasLegacyQemu) "Built-in" else "Not installed")
                }
            }

            SectionLabel(stringResource(R.string.engine_section_diagnostics))
            SettingsGroup(Modifier.staggeredEntrance(3)) {
                SettingsRow(Icons.Filled.Refresh, "Refresh hardware summary", subtitle = null, onClick = vm::refresh)
                SettingsDivider()
                SettingsRow(Icons.Filled.Description, "View Banyan Engine report", subtitle = null, onClick = vm::buildReport)
            }
        }
    }

    report?.let { text ->
        AlertDialog(
            onDismissRequest = vm::clearReport,
            title = { Text("Banyan Engine report") },
            text = {
                Column(Modifier.verticalScroll(rememberScrollState())) {
                    Text(text, style = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace))
                }
            },
            confirmButton = {
                TextButton(onClick = vm::clearReport) { Text(stringResource(android.R.string.ok)) }
            },
        )
    }
}

@Composable
private fun InfoRow(label: String, value: String) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .padding(horizontal = 20.dp, vertical = 14.dp),
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Text(label, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Text(value, style = MaterialTheme.typography.bodyMedium)
    }
}
