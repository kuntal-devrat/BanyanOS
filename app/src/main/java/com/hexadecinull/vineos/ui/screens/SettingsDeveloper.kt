package com.hexadecinull.vineos.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Description
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Troubleshoot
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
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
import com.hexadecinull.vineos.ui.components.SettingsSwitchRow
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.theme.staggeredEntrance
import com.hexadecinull.vineos.ui.viewmodel.DeveloperViewModel
import com.hexadecinull.vineos.ui.viewmodel.EngineCheck
import kotlinx.coroutines.launch

@Composable
fun DeveloperSettingsScreen(settings: AppSettings, update: SettingsUpdate, onBack: () -> Unit, modifier: Modifier = Modifier) {
    val vm: DeveloperViewModel = hiltViewModel()
    val test by vm.test.collectAsStateWithLifecycle()
    val scope = rememberCoroutineScope()
    var reportText by remember { mutableStateOf<String?>(null) }

    VineScaffold(title = stringResource(R.string.settings_developer), onBack = onBack, modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
        ) {
            SectionLabel(stringResource(R.string.developer_section_display))
            SettingsGroup(Modifier.staggeredEntrance(0)) {
                SettingsSwitchRow(
                    icon = Icons.Filled.Speed,
                    title = stringResource(R.string.developer_stats),
                    subtitle = stringResource(R.string.developer_stats_desc),
                    checked = settings.showDisplayStats,
                    onCheckedChange = { v -> update { it.copy(showDisplayStats = v) } },
                )
            }

            SectionLabel("Banyan Engine checks")
            SettingsGroup(Modifier.staggeredEntrance(1)) {
                SettingsRow(
                    icon = Icons.Filled.Troubleshoot,
                    title = "Run Banyan Engine self test",
                    subtitle = "Runs seccomp gate probe and verifies bundled runtime binaries",
                    onClick = vm::runSelfTest,
                )
                SettingsDivider()
                SettingsRow(
                    icon = Icons.Filled.Description,
                    title = "Show device report",
                    subtitle = null,
                    onClick = { scope.launch { reportText = vm.deviceReport() } },
                )
            }

            if (test.running || test.results != null) {
                SettingsGroup(Modifier.staggeredEntrance(2)) {
                    Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        if (test.running) {
                            CircularProgressIndicator(modifier = Modifier.size(20.dp))
                        } else {
                            test.results.orEmpty().forEach { CheckLine(it) }
                        }
                    }
                }
            }
        }
    }

    reportText?.let { text ->
        AlertDialog(
            onDismissRequest = { reportText = null },
            title = { Text("Banyan Engine report") },
            text = {
                Column(Modifier.verticalScroll(rememberScrollState())) {
                    Text(text, style = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace))
                }
            },
            confirmButton = {
                TextButton(onClick = { reportText = null }) { Text(stringResource(android.R.string.ok)) }
            },
        )
    }
}

@Composable
private fun CheckLine(check: EngineCheck) {
    Row(verticalAlignment = Alignment.Top, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Icon(
            if (check.ok) Icons.Filled.Check else Icons.Filled.Close,
            contentDescription = null,
            tint = if (check.ok) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.error,
            modifier = Modifier.size(20.dp),
        )
        Column {
            Text(check.name, style = MaterialTheme.typography.bodyLarge)
            if (check.detail.isNotBlank()) {
                Text(check.detail, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
    }
}
