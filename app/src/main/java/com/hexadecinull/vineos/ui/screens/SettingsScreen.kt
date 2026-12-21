package com.hexadecinull.vineos.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.outlined.AddToHomeScreen
import androidx.compose.material.icons.filled.Bolt
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Description
import androidx.compose.material.icons.filled.DeveloperMode
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.Language
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.Palette
import androidx.compose.material.icons.filled.PhoneAndroid
import androidx.compose.material.icons.filled.Shield
import androidx.compose.material.icons.filled.Smartphone
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.PrivilegeMode
import com.hexadecinull.vineos.domain.VineVMManager
import com.hexadecinull.vineos.ui.components.SectionLabel
import com.hexadecinull.vineos.ui.components.SettingsDivider
import com.hexadecinull.vineos.ui.components.SettingsGroup
import com.hexadecinull.vineos.ui.components.SettingsNavRow
import com.hexadecinull.vineos.ui.components.SettingsRow
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.theme.staggeredEntrance
import com.hexadecinull.vineos.ui.viewmodel.EngineViewModel
import com.hexadecinull.vineos.ui.viewmodel.SettingsViewModel

data class SettingsActions(
    val onAppearance: () -> Unit,
    val onLanguage: () -> Unit,
    val onVm: () -> Unit,
    val onDisplay: () -> Unit,
    val onEngine: () -> Unit,
    val onDeveloper: () -> Unit,
    val onShortcuts: () -> Unit,
    val onTerminal: () -> Unit,
    val onLogs: () -> Unit,
    val onDebug: () -> Unit,
    val onAbout: () -> Unit,
)

/** The settings index. Terminal, Developer and Debug show only while developer mode is on. */
@Composable
fun SettingsScreen(
    settings: AppSettings,
    actions: SettingsActions,
    modifier: Modifier = Modifier,
    settingsViewModel: SettingsViewModel = hiltViewModel(),
) {
    val engine: EngineViewModel = hiltViewModel()
    val developer by settingsViewModel.developerEnabled.collectAsStateWithLifecycle()
    val mode by engine.activeMode.collectAsStateWithLifecycle()
    LaunchedEffect(Unit) { engine.refresh() }

    VineScaffold(title = stringResource(R.string.nav_settings), modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
        ) {
            val privilegeText = stringResource(R.string.engine_state_none)
            EngineStatusCard(privilegeText, settings.privilegeMode, actions.onEngine, Modifier.staggeredEntrance(0))

            SectionLabel(stringResource(R.string.settings_section_app))
            SettingsGroup(Modifier.staggeredEntrance(1)) {
                SettingsNavRow(
                    Icons.Filled.Palette,
                    stringResource(R.string.settings_appearance),
                    stringResource(R.string.settings_appearance_desc),
                    actions.onAppearance,
                )
                SettingsDivider()
                SettingsNavRow(
                    Icons.Filled.Language,
                    stringResource(R.string.settings_language),
                    stringResource(R.string.settings_language_desc),
                    actions.onLanguage,
                )
            }

            SectionLabel(stringResource(R.string.settings_section_vm))
            SettingsGroup(Modifier.staggeredEntrance(2)) {
                SettingsNavRow(
                    Icons.Filled.Memory,
                    stringResource(R.string.settings_vm),
                    stringResource(R.string.settings_vm_desc),
                    actions.onVm,
                )
                SettingsDivider()
                SettingsNavRow(
                    Icons.Filled.Smartphone,
                    stringResource(R.string.settings_display),
                    stringResource(R.string.settings_display_desc),
                    actions.onDisplay,
                )
                SettingsDivider()
                SettingsNavRow(
                    Icons.Filled.Shield,
                    stringResource(R.string.settings_engine),
                    stringResource(R.string.settings_engine_desc),
                    actions.onEngine,
                )
                SettingsDivider()
                SettingsNavRow(
                    Icons.AutoMirrored.Outlined.AddToHomeScreen,
                    stringResource(R.string.settings_shortcuts),
                    stringResource(R.string.settings_shortcuts_desc),
                    actions.onShortcuts,
                )
            }

            SectionLabel(stringResource(R.string.settings_section_tools))
            SettingsGroup(Modifier.staggeredEntrance(3)) {
                if (developer && !BuildConfig.DEBUG) {
                    SettingsRow(
                        icon = Icons.Filled.DeveloperMode,
                        title = stringResource(R.string.settings_dev_on_title),
                        subtitle = stringResource(R.string.settings_dev_on_desc),
                        trailing = {
                            TextButton(onClick = settingsViewModel::turnOffDeveloper) {
                                Text(stringResource(R.string.settings_dev_turn_off))
                            }
                        },
                    )
                    SettingsDivider()
                }
                if (developer) {
                    SettingsNavRow(
                        Icons.Filled.Code,
                        stringResource(R.string.settings_terminal),
                        stringResource(R.string.settings_terminal_desc),
                        actions.onTerminal,
                    )
                    SettingsDivider()
                }
                SettingsNavRow(
                    Icons.Filled.Description,
                    stringResource(R.string.settings_logs),
                    stringResource(R.string.settings_logs_desc),
                    actions.onLogs,
                )
                if (developer) {
                    SettingsDivider()
                    SettingsNavRow(
                        Icons.Filled.DeveloperMode,
                        stringResource(R.string.settings_developer),
                        stringResource(R.string.settings_developer_desc),
                        actions.onDeveloper,
                    )
                    SettingsDivider()
                    SettingsNavRow(
                        Icons.Filled.Bolt,
                        stringResource(R.string.settings_debug),
                        stringResource(R.string.settings_debug_desc),
                        actions.onDebug,
                    )
                }
            }

            Spacer(Modifier.height(12.dp))
            SettingsGroup(Modifier.staggeredEntrance(4)) {
                SettingsNavRow(
                    Icons.Filled.Info,
                    stringResource(R.string.settings_about),
                    stringResource(R.string.settings_about_desc, BuildConfig.VERSION_NAME),
                    actions.onAbout,
                )
            }
        }
    }
}

@Composable
private fun EngineStatusCard(text: String, preferred: PrivilegeMode, onClick: () -> Unit, modifier: Modifier = Modifier) {
    Surface(
        onClick = onClick,
        modifier = modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp, vertical = 4.dp),
        shape = RoundedCornerShape(28.dp),
        color = MaterialTheme.colorScheme.primaryContainer,
    ) {
        Row(
            modifier = Modifier.padding(20.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Surface(shape = RoundedCornerShape(16.dp), color = MaterialTheme.colorScheme.primary, modifier = Modifier.size(48.dp)) {
                Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                    Icon(Icons.Filled.PhoneAndroid, contentDescription = null, tint = MaterialTheme.colorScheme.onPrimary)
                }
            }
            Column(Modifier.weight(1f)) {
                Text(
                    stringResource(R.string.engine_card_title),
                    style = MaterialTheme.typography.titleMedium,
                    color = MaterialTheme.colorScheme.onPrimaryContainer,
                )
                Text(
                    text,
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onPrimaryContainer.copy(alpha = 0.85f),
                )
                Text(
                    stringResource(R.string.engine_card_mode, stringResource(preferred.labelRes)),
                    style = MaterialTheme.typography.labelMedium,
                    color = MaterialTheme.colorScheme.onPrimaryContainer.copy(alpha = 0.7f),
                )
            }
        }
    }
}
