package com.hexadecinull.vineos.ui.screens

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.AdminPanelSettings
import androidx.compose.material.icons.filled.Animation
import androidx.compose.material.icons.filled.AspectRatio
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Dashboard
import androidx.compose.material.icons.filled.HighQuality
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.PhoneAndroid
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Storage
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material.icons.filled.Videocam
import androidx.compose.material.icons.filled.Wifi
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.GuestResolution
import com.hexadecinull.vineos.data.models.NavButtonsMode
import com.hexadecinull.vineos.data.models.PerfProfile
import com.hexadecinull.vineos.data.models.ScreenFit
import com.hexadecinull.vineos.ui.components.SectionLabel
import com.hexadecinull.vineos.ui.components.SettingsChoiceRow
import com.hexadecinull.vineos.ui.components.SettingsDivider
import com.hexadecinull.vineos.ui.components.SettingsGroup
import com.hexadecinull.vineos.ui.components.SettingsSliderRow
import com.hexadecinull.vineos.ui.components.SettingsSwitchRow
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.components.gpuBackendLabel
import com.hexadecinull.vineos.ui.components.offered
import com.hexadecinull.vineos.ui.components.rememberGpuSupport

val RAM_STEPS_MB = listOf(512, 768, 1024, 1536, 2048, 3072, 4096, 6144, 8192)
val STORAGE_STEPS_MB = listOf(2048, 4096, 8192, 16384, 32768, 65536)
val FPS_CAPS = listOf(0, 24, 30, 45, 60, 90, 120)

fun formatMemory(mb: Int): String = if (mb >= 1024 && mb % 1024 == 0) "${mb / 1024} GB" else "$mb MB"

/** Defaults for new instances: CPU, memory, graphics and performance. */
@Composable
fun VmSettingsScreen(settings: AppSettings, update: SettingsUpdate, onBack: () -> Unit, modifier: Modifier = Modifier) {
    val gpu = rememberGpuSupport()
    val maxCores = remember { Runtime.getRuntime().availableProcessors().coerceIn(1, 16) }
    val ramIndex = RAM_STEPS_MB.indexOfFirst { it >= settings.defaultRamMb }.let { if (it < 0) RAM_STEPS_MB.lastIndex else it }

    VineScaffold(title = stringResource(R.string.settings_vm), onBack = onBack, modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
        ) {
            Text(
                stringResource(R.string.vm_defaults_hint),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 24.dp, vertical = 8.dp),
            )

            SectionLabel(stringResource(R.string.vm_section_resources))
            SettingsGroup {
                SettingsSliderRow(
                    icon = Icons.Filled.Memory,
                    title = stringResource(R.string.default_ram),
                    valueLabel = formatMemory(RAM_STEPS_MB[ramIndex]),
                    value = ramIndex.toFloat(),
                    range = 0f..RAM_STEPS_MB.lastIndex.toFloat(),
                    steps = RAM_STEPS_MB.size - 2,
                    onValueChange = { v -> update { it.copy(defaultRamMb = RAM_STEPS_MB[v.toInt().coerceIn(0, RAM_STEPS_MB.lastIndex)]) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.Storage,
                    title = stringResource(R.string.default_storage),
                    options = STORAGE_STEPS_MB,
                    selected = STORAGE_STEPS_MB.firstOrNull { it >= settings.defaultStorageMb } ?: STORAGE_STEPS_MB.last(),
                    label = { formatMemory(it) },
                    onSelected = { v -> update { it.copy(defaultStorageMb = v) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.Speed,
                    title = stringResource(R.string.default_cpu),
                    options = (0..maxCores).toList(),
                    selected = settings.defaultCpuCores.coerceIn(0, maxCores),
                    label = { if (it == 0) stringResource(R.string.cpu_auto) else stringResource(R.string.cpu_cores, it) },
                    onSelected = { v -> update { it.copy(defaultCpuCores = v) } },
                )
            }

            SectionLabel(stringResource(R.string.vm_section_graphics))
            SettingsGroup {
                SettingsChoiceRow(
                    icon = Icons.Filled.Dashboard,
                    title = stringResource(R.string.graphics_backend),
                    options = gpu.offered(),
                    selected = settings.defaultGpu,
                    label = { gpuBackendLabel(it) },
                    description = { stringResource(it.descRes) },
                    onSelected = { v -> update { it.copy(defaultGpu = v) } },
                )
                SettingsDivider()
                Text(
                    text = when {
                        gpu.vulkanUsable -> stringResource(R.string.gpu_info_vulkan, gpu.vulkanVersion, gpu.gles)
                        gpu.vulkan -> stringResource(R.string.gpu_info_vulkan_unusable, gpu.vulkanVersion, gpu.gles)
                        else -> stringResource(R.string.gpu_info_no_vulkan, gpu.gles)
                    },
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(horizontal = 76.dp, vertical = 10.dp),
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.Videocam,
                    title = stringResource(R.string.fps_cap),
                    options = FPS_CAPS,
                    selected = settings.defaultFpsCap,
                    label = { if (it == 0) stringResource(R.string.fps_unlimited) else stringResource(R.string.fps_value, it) },
                    onSelected = { v -> update { it.copy(defaultFpsCap = v) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.Tune,
                    title = stringResource(R.string.perf_profile),
                    options = PerfProfile.entries,
                    selected = settings.defaultPerf,
                    label = { stringResource(it.labelRes) },
                    description = { stringResource(it.descRes) },
                    onSelected = { v -> update { it.copy(defaultPerf = v) } },
                )
            }

            SectionLabel(stringResource(R.string.vm_section_system))
            SettingsGroup {
                SettingsSwitchRow(
                    icon = Icons.Filled.Wifi,
                    title = stringResource(R.string.guest_network),
                    subtitle = stringResource(R.string.guest_network_desc),
                    checked = settings.guestNetwork,
                    onCheckedChange = { v -> update { it.copy(guestNetwork = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.Animation,
                    title = stringResource(R.string.ashmem_shim),
                    subtitle = stringResource(R.string.ashmem_shim_desc),
                    checked = settings.ashmemShim,
                    onCheckedChange = { v -> update { it.copy(ashmemShim = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.AdminPanelSettings,
                    title = stringResource(R.string.allow_root_instances),
                    subtitle = stringResource(R.string.allow_root_instances_desc),
                    checked = settings.allowRootInstances,
                    onCheckedChange = { v -> update { it.copy(allowRootInstances = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.Code,
                    title = stringResource(R.string.show_technical_info),
                    subtitle = stringResource(R.string.show_technical_info_desc),
                    checked = settings.showTechnicalInfo,
                    onCheckedChange = { v -> update { it.copy(showTechnicalInfo = v) } },
                )
            }
        }
    }
}

/** Guest resolution, screen fit, frame rate cap and the on screen navigation buttons. */
@Composable
fun DisplaySettingsScreen(settings: AppSettings, update: SettingsUpdate, onBack: () -> Unit, modifier: Modifier = Modifier) {
    VineScaffold(title = stringResource(R.string.settings_display), onBack = onBack, modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
        ) {
            Text(
                stringResource(R.string.display_settings_hint),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 24.dp, vertical = 8.dp),
            )
            SettingsGroup {
                SettingsChoiceRow(
                    icon = Icons.Filled.AspectRatio,
                    title = stringResource(R.string.screen_fit),
                    options = ScreenFit.entries,
                    selected = settings.screenFit,
                    label = { stringResource(it.labelRes) },
                    description = { stringResource(it.descRes) },
                    onSelected = { v -> update { it.copy(screenFit = v) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.HighQuality,
                    title = stringResource(R.string.guest_resolution),
                    options = GuestResolution.entries,
                    selected = settings.guestResolution,
                    label = { stringResource(it.labelRes) },
                    description = { stringResource(it.descRes) },
                    onSelected = { v -> update { it.copy(guestResolution = v) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.PhoneAndroid,
                    title = stringResource(R.string.nav_buttons),
                    options = NavButtonsMode.entries,
                    selected = settings.navButtons,
                    label = { stringResource(it.labelRes) },
                    description = { stringResource(it.descRes) },
                    onSelected = { v -> update { it.copy(navButtons = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.AspectRatio,
                    title = stringResource(R.string.avoid_cutout),
                    subtitle = stringResource(R.string.avoid_cutout_desc),
                    checked = settings.avoidCutout,
                    onCheckedChange = { v -> update { it.copy(avoidCutout = v) } },
                )
            }
        }
    }
}
