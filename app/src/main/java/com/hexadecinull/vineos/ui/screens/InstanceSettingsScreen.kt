package com.hexadecinull.vineos.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Animation
import androidx.compose.material.icons.filled.AspectRatio
import androidx.compose.material.icons.filled.Casino
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Public
import androidx.compose.material.icons.filled.RestartAlt
import androidx.compose.material.icons.filled.Schedule
import androidx.compose.material.icons.filled.Smartphone
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Terminal
import androidx.compose.material.icons.filled.Timer
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material.icons.filled.Videocam
import androidx.compose.material.icons.filled.Wifi
import androidx.compose.material.icons.filled.ZoomIn
import androidx.compose.material3.AssistChip
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.DevicePresets
import com.hexadecinull.vineos.data.models.DeviceSpoof
import com.hexadecinull.vineos.data.models.GpuBackend
import com.hexadecinull.vineos.data.models.GuestResolution
import com.hexadecinull.vineos.data.models.InstanceSettings
import com.hexadecinull.vineos.data.models.PerfProfile
import com.hexadecinull.vineos.data.models.VMStatus
import com.hexadecinull.vineos.helper.HelperProtocol
import com.hexadecinull.vineos.ui.components.ExpandSection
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
import com.hexadecinull.vineos.ui.viewmodel.InstanceSettingsViewModel
import java.util.TimeZone

private val NETWORK_OPTIONS = listOf("", "nat", "none")
private val BOOT_TIMEOUTS = listOf(0, 60, 120, 180, 300, 600)
private val SECURITY_PATCH = Regex("^\\d{4}-\\d{2}-\\d{2}$")
private val DPI_CHOICES = listOf(0, 240, 320, 400, 480, 560)
private val ZRAM_CHOICES = listOf(-1, 0, 256, 512, 1024, 2048)
private val GRACE_CHOICES = listOf(-1, 10, 25, 40, 45, 60, 120)

/** Per instance overrides of the app wide settings, and the device spoofing options. */
@Composable
fun InstanceSettingsScreen(instanceId: String, global: AppSettings, onBack: () -> Unit, modifier: Modifier = Modifier) {
    val vm: InstanceSettingsViewModel = hiltViewModel()
    val instance by vm.instance.collectAsStateWithLifecycle()
    val settings by vm.settings.collectAsStateWithLifecycle()
    LaunchedEffect(instanceId) { vm.load(instanceId) }

    val inst = instance
    val maxCores = remember { Runtime.getRuntime().availableProcessors().coerceIn(1, 16) }
    val running = inst != null && inst.status != VMStatus.STOPPED && inst.status != VMStatus.ERROR
    val developer = BuildConfig.DEBUG || global.developerUnlocked

    VineScaffold(title = stringResource(R.string.instance_settings_title), onBack = onBack, modifier = modifier) { padding ->
        if (inst == null) return@VineScaffold
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 32.dp),
        ) {
            if (running) {
                Surface(
                    shape = RoundedCornerShape(16.dp),
                    color = MaterialTheme.colorScheme.tertiaryContainer,
                    modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 4.dp),
                ) {
                    Text(
                        stringResource(R.string.instance_settings_restart_note),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onTertiaryContainer,
                        modifier = Modifier.padding(16.dp),
                    )
                }
            }

            SectionLabel(stringResource(R.string.instance_section_general))
            SettingsGroup {
                OutlinedTextField(
                    value = inst.name,
                    onValueChange = { v -> vm.updateBasics(v, inst.iconEmoji, inst.ramMb, inst.cpuCores) },
                    label = { Text(stringResource(R.string.create_name_label)) },
                    singleLine = true,
                    shape = RoundedCornerShape(16.dp),
                    modifier = Modifier.fillMaxWidth().padding(16.dp),
                )
                SettingsDivider()
                val ramIndex = RAM_STEPS_MB.indexOfFirst { it >= inst.ramMb }.let { if (it < 0) RAM_STEPS_MB.lastIndex else it }
                SettingsSliderRow(
                    icon = Icons.Filled.Memory,
                    title = stringResource(R.string.default_ram),
                    valueLabel = formatMemory(RAM_STEPS_MB[ramIndex]),
                    value = ramIndex.toFloat(),
                    range = 0f..RAM_STEPS_MB.lastIndex.toFloat(),
                    steps = RAM_STEPS_MB.size - 2,
                    onValueChange = { v ->
                        vm.updateBasics(
                            inst.name,
                            inst.iconEmoji,
                            RAM_STEPS_MB[v.toInt().coerceIn(0, RAM_STEPS_MB.lastIndex)],
                            inst.cpuCores,
                        )
                    },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.Speed,
                    title = stringResource(R.string.default_cpu),
                    options = (0..maxCores).toList(),
                    selected = inst.cpuCores.coerceIn(0, maxCores),
                    label = { if (it == 0) stringResource(R.string.cpu_auto) else stringResource(R.string.cpu_cores, it) },
                    onSelected = { v -> vm.updateBasics(inst.name, inst.iconEmoji, inst.ramMb, v) },
                )
            }

            SectionLabel(stringResource(R.string.instance_section_graphics))
            SettingsGroup {
                SettingsChoiceRow(
                    icon = Icons.Filled.Tune,
                    title = stringResource(R.string.graphics_backend),
                    options = listOf<GpuBackend?>(null) + rememberGpuSupport().offered(),
                    selected = settings.gpu.takeIf { it.isNotBlank() }?.let { GpuBackend.fromName(it) },
                    label = {
                        if (it == null) {
                            stringResource(R.string.instance_use_global, gpuBackendLabel(global.defaultGpu))
                        } else {
                            gpuBackendLabel(it)
                        }
                    },
                    description = { it?.let { g -> stringResource(g.descRes) } },
                    onSelected = { v -> vm.update { it.copy(gpu = v?.name.orEmpty()) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.Speed,
                    title = stringResource(R.string.perf_profile),
                    options = listOf<PerfProfile?>(null) + PerfProfile.entries,
                    selected = settings.perf.takeIf { it.isNotBlank() }?.let { PerfProfile.fromName(it) },
                    label = {
                        if (it == null) {
                            stringResource(R.string.instance_use_global, stringResource(global.defaultPerf.labelRes))
                        } else {
                            stringResource(it.labelRes)
                        }
                    },
                    description = { it?.let { p -> stringResource(p.descRes) } },
                    onSelected = { v -> vm.update { it.copy(perf = v?.name.orEmpty()) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.Videocam,
                    title = stringResource(R.string.fps_cap),
                    options = listOf(-1) + FPS_CAPS,
                    selected = settings.fpsCap,
                    label = {
                        when (it) {
                            -1 -> {
                                val default = if (global.defaultFpsCap == 0) {
                                    stringResource(R.string.fps_unlimited)
                                } else {
                                    stringResource(R.string.fps_value, global.defaultFpsCap)
                                }
                                stringResource(R.string.instance_use_global, default)
                            }
                            0 -> stringResource(R.string.fps_unlimited)
                            else -> stringResource(R.string.fps_value, it)
                        }
                    },
                    onSelected = { v -> vm.update { it.copy(fpsCap = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.Animation,
                    title = stringResource(R.string.ashmem_shim),
                    subtitle = stringResource(R.string.ashmem_shim_desc),
                    checked = settings.ashmemShim,
                    onCheckedChange = { v -> vm.update { it.copy(ashmemShim = v) } },
                )
            }

            SectionLabel(stringResource(R.string.instance_section_system))
            SettingsGroup {
                SettingsChoiceRow(
                    icon = Icons.Filled.Wifi,
                    title = stringResource(R.string.instance_network),
                    options = NETWORK_OPTIONS,
                    selected = settings.network,
                    label = {
                        when (it) {
                            "nat" -> stringResource(R.string.instance_network_nat)
                            "none" -> stringResource(R.string.instance_network_none)
                            else -> {
                                val default = if (global.guestNetwork) R.string.instance_network_nat else R.string.instance_network_none
                                stringResource(R.string.instance_use_global, stringResource(default))
                            }
                        }
                    },
                    onSelected = { v -> vm.update { it.copy(network = v) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    icon = Icons.Filled.Schedule,
                    title = stringResource(R.string.instance_boot_timeout),
                    options = BOOT_TIMEOUTS,
                    selected = settings.bootTimeoutSeconds,
                    label = { if (it == 0) stringResource(R.string.instance_boot_default) else stringResource(R.string.idle_seconds, it) },
                    onSelected = { v -> vm.update { it.copy(bootTimeoutSeconds = v) } },
                )
                SettingsDivider()
                val zoneValid = settings.timezone.isBlank() || settings.timezone.matches(Regex("^[A-Za-z_]+(/[A-Za-z0-9_+-]+)*$"))
                Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(
                        value = settings.timezone,
                        onValueChange = { v -> vm.update { it.copy(timezone = v.trim()) } },
                        label = { Text(stringResource(R.string.instance_timezone)) },
                        supportingText = {
                            Text(if (zoneValid) stringResource(R.string.instance_timezone_hint) else stringResource(R.string.field_invalid))
                        },
                        isError = !zoneValid,
                        singleLine = true,
                        shape = RoundedCornerShape(16.dp),
                        leadingIcon = { Icon(Icons.Filled.Public, contentDescription = null) },
                        modifier = Modifier.fillMaxWidth(),
                    )
                    OutlinedButton(onClick = { vm.update { it.copy(timezone = TimeZone.getDefault().id) } }) {
                        Text(stringResource(R.string.instance_timezone_use_device))
                    }
                }
                SettingsDivider()
                val pkgValid = settings.launchPackage.isBlank() || HelperProtocol.isValidPackageName(settings.launchPackage)
                OutlinedTextField(
                    value = settings.launchPackage,
                    onValueChange = { v -> vm.update { it.copy(launchPackage = v.trim()) } },
                    label = { Text(stringResource(R.string.instance_launch_package)) },
                    supportingText = {
                        Text(
                            if (pkgValid) stringResource(R.string.instance_launch_package_hint) else stringResource(R.string.field_invalid),
                        )
                    },
                    isError = !pkgValid,
                    singleLine = true,
                    shape = RoundedCornerShape(16.dp),
                    leadingIcon = { Icon(Icons.Filled.PlayArrow, contentDescription = null) },
                    modifier = Modifier.fillMaxWidth().padding(16.dp),
                )
            }

            if (developer) {
                SectionLabel(stringResource(R.string.instance_section_vm))
                SettingsGroup {
                    Text(
                        stringResource(R.string.instance_vm_note),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(horizontal = 16.dp, vertical = 12.dp),
                    )
                    SettingsDivider()
                    VmOverrides(settings = settings, global = global, onChange = { transform -> vm.update(transform) })
                }
            }

            SectionLabel(stringResource(R.string.spoof_title))
            SettingsGroup {
                SettingsSwitchRow(
                    icon = Icons.Filled.Smartphone,
                    title = stringResource(R.string.spoof_enable),
                    subtitle = stringResource(R.string.spoof_enable_desc),
                    checked = settings.spoof.enabled,
                    onCheckedChange = { v -> vm.updateSpoof { it.copy(enabled = v) } },
                )
            }
            ExpandSection(visible = settings.spoof.enabled) {
                SpoofEditor(
                    spoof = settings.spoof,
                    androidRelease = Regex("\\d+(\\.\\d+)*").find(inst.androidVersionDisplay)?.value ?: "14",
                    onChange = { transform -> vm.updateSpoof(transform) },
                )
            }
        }
    }
}

@Composable
private fun VmOverrides(settings: InstanceSettings, global: AppSettings, onChange: ((InstanceSettings) -> InstanceSettings) -> Unit) {
    SettingsChoiceRow(
        icon = Icons.Filled.AspectRatio,
        title = stringResource(R.string.instance_resolution),
        options = listOf<GuestResolution?>(null) + GuestResolution.entries,
        selected = settings.resolution.takeIf { it.isNotBlank() }?.let { GuestResolution.fromName(it) },
        label = {
            if (it == null) {
                stringResource(R.string.instance_use_global, stringResource(global.guestResolution.labelRes))
            } else {
                stringResource(it.labelRes)
            }
        },
        description = { it?.let { r -> stringResource(r.descRes) } },
        onSelected = { v -> onChange { it.copy(resolution = v?.name.orEmpty()) } },
    )
    SettingsDivider()
    SettingsChoiceRow(
        icon = Icons.Filled.ZoomIn,
        title = stringResource(R.string.instance_dpi),
        options = DPI_CHOICES,
        selected = settings.dpi.takeIf { it in DPI_CHOICES } ?: 0,
        label = { if (it == 0) stringResource(R.string.instance_dpi_auto) else stringResource(R.string.instance_dpi_value, it) },
        onSelected = { v -> onChange { it.copy(dpi = v) } },
    )
    SettingsDivider()
    SettingsChoiceRow(
        icon = Icons.Filled.Memory,
        title = stringResource(R.string.instance_zram),
        options = ZRAM_CHOICES,
        selected = settings.zramMb.takeIf { it in ZRAM_CHOICES } ?: -1,
        label = {
            when (it) {
                -1 -> {
                    val default = if (global.defaultZramMb == 0) {
                        stringResource(R.string.developer_zram_auto)
                    } else {
                        stringResource(R.string.developer_megabytes, global.defaultZramMb)
                    }
                    stringResource(R.string.instance_use_global, default)
                }
                0 -> stringResource(R.string.instance_zram_off)
                else -> stringResource(R.string.developer_megabytes, it)
            }
        },
        onSelected = { v -> onChange { it.copy(zramMb = v) } },
    )
    SettingsDivider()
    SettingsChoiceRow(
        icon = Icons.Filled.Timer,
        title = stringResource(R.string.instance_grace),
        options = GRACE_CHOICES,
        selected = settings.shutdownGraceSeconds.takeIf { it in GRACE_CHOICES } ?: -1,
        label = {
            val seconds = if (it == -1) global.shutdownGraceSeconds else it
            val text = stringResource(R.string.developer_seconds, seconds)
            if (it == -1) stringResource(R.string.instance_use_global, text) else text
        },
        description = { stringResource(R.string.developer_grace_desc) },
        onSelected = { v -> onChange { it.copy(shutdownGraceSeconds = v) } },
    )
    SettingsDivider()
    val argsValid = settings.bootArgs.length <= 512
    OutlinedTextField(
        value = settings.bootArgs,
        onValueChange = { v -> onChange { it.copy(bootArgs = v) } },
        label = { Text(stringResource(R.string.instance_boot_args)) },
        supportingText = {
            Text(if (argsValid) stringResource(R.string.instance_boot_args_hint) else stringResource(R.string.field_invalid))
        },
        isError = !argsValid,
        textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace),
        maxLines = 4,
        shape = RoundedCornerShape(16.dp),
        leadingIcon = { Icon(Icons.Filled.Terminal, contentDescription = null) },
        modifier = Modifier.fillMaxWidth().padding(16.dp),
    )
}

@Composable
private fun SpoofEditor(spoof: DeviceSpoof, androidRelease: String, onChange: ((DeviceSpoof) -> DeviceSpoof) -> Unit) {
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Text(
            stringResource(R.string.spoof_presets),
            style = MaterialTheme.typography.labelLarge,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 24.dp, vertical = 8.dp),
        )
        LazyRow(
            contentPadding = androidx.compose.foundation.layout.PaddingValues(horizontal = 16.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            items(DevicePresets.all) { preset ->
                AssistChip(onClick = { onChange { it.withPreset(preset) } }, label = { Text(preset.label) })
            }
        }
        Row(Modifier.padding(horizontal = 16.dp, vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            FilledTonalButton(onClick = { onChange { it.withFreshIdentifiers() } }) {
                Icon(Icons.Filled.Casino, contentDescription = null)
                Spacer(Modifier.width(8.dp))
                Text(stringResource(R.string.spoof_randomize))
            }
            OutlinedButton(onClick = { onChange { DeviceSpoof(enabled = true) } }) {
                Icon(Icons.Filled.RestartAlt, contentDescription = null)
                Spacer(Modifier.width(8.dp))
                Text(stringResource(R.string.spoof_reset))
            }
        }

        SectionLabel(stringResource(R.string.spoof_section_identity))
        SettingsGroup {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                SpoofField(R.string.spoof_brand, spoof.brand, "google") { v -> onChange { it.copy(brand = v) } }
                SpoofField(R.string.spoof_manufacturer, spoof.manufacturer, "Google") { v -> onChange { it.copy(manufacturer = v) } }
                SpoofField(R.string.spoof_model, spoof.model, "Pixel 9 Pro") { v -> onChange { it.copy(model = v) } }
                SpoofField(R.string.spoof_device, spoof.device, "caiman") { v -> onChange { it.copy(device = v) } }
                SpoofField(R.string.spoof_product, spoof.name, "caiman") { v -> onChange { it.copy(name = v) } }
                SpoofField(R.string.spoof_marketname, spoof.marketName, "Pixel 9 Pro") { v -> onChange { it.copy(marketName = v) } }
                SpoofField(R.string.spoof_device_name, spoof.deviceName, "Pixel 9 Pro") { v -> onChange { it.copy(deviceName = v) } }
            }
        }

        SectionLabel(stringResource(R.string.spoof_section_hardware))
        SettingsGroup {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                SpoofField(R.string.spoof_board, spoof.board, "caiman") { v -> onChange { it.copy(board = v) } }
                SpoofField(R.string.spoof_platform, spoof.platform, "gs4") { v -> onChange { it.copy(platform = v) } }
                SpoofField(R.string.spoof_serial, spoof.serial, "ABC123DEF456", capitalize = true) { v -> onChange { it.copy(serial = v) } }
                val idValid = spoof.androidId.isBlank() || DeviceSpoof.isValidAndroidId(spoof.androidId)
                OutlinedTextField(
                    value = spoof.androidId,
                    onValueChange = { v -> onChange { it.copy(androidId = v.trim().lowercase()) } },
                    label = { Text(stringResource(R.string.spoof_android_id)) },
                    supportingText = {
                        Text(stringResource(if (idValid) R.string.spoof_android_id_hint else R.string.spoof_android_id_invalid))
                    },
                    isError = !idValid,
                    singleLine = true,
                    shape = RoundedCornerShape(16.dp),
                    modifier = Modifier.fillMaxWidth(),
                )
            }
        }

        SectionLabel(stringResource(R.string.spoof_section_build))
        SettingsGroup {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                SpoofField(R.string.spoof_build_id, spoof.buildId, "AP4A.250105.002") { v -> onChange { it.copy(buildId = v) } }
                SpoofField(R.string.spoof_display_id, spoof.displayId, "AP4A.250105.002") { v -> onChange { it.copy(displayId = v) } }
                SpoofField(R.string.spoof_incremental, spoof.incremental, "12650000") { v -> onChange { it.copy(incremental = v) } }
                val patchValid = spoof.securityPatch.isBlank() || SECURITY_PATCH.matches(spoof.securityPatch)
                OutlinedTextField(
                    value = spoof.securityPatch,
                    onValueChange = { v -> onChange { it.copy(securityPatch = v.trim()) } },
                    label = { Text(stringResource(R.string.spoof_security_patch)) },
                    supportingText = { Text(if (patchValid) "2025-01-05" else stringResource(R.string.spoof_patch_invalid)) },
                    isError = !patchValid,
                    singleLine = true,
                    shape = RoundedCornerShape(16.dp),
                    keyboardOptions = KeyboardOptions(capitalization = KeyboardCapitalization.None),
                    modifier = Modifier.fillMaxWidth(),
                )
            }
            SettingsDivider()
            SettingsSwitchRow(
                icon = Icons.Filled.Code,
                title = stringResource(R.string.spoof_auto_fingerprint),
                subtitle = stringResource(R.string.spoof_auto_fingerprint_desc),
                checked = spoof.autoFingerprint,
                onCheckedChange = { v -> onChange { it.copy(autoFingerprint = v) } },
            )
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                SpoofField(
                    R.string.spoof_fingerprint,
                    spoof.fingerprint,
                    "google/caiman/caiman:15/AP4A.250105.002/12650000:user/release-keys",
                ) { v ->
                    onChange { it.copy(fingerprint = v) }
                }
                val resolved = spoof.resolvedFingerprint(androidRelease)
                Text(
                    if (resolved.isBlank()) {
                        stringResource(R.string.spoof_fingerprint_none)
                    } else {
                        stringResource(R.string.spoof_fingerprint_preview, resolved)
                    },
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
        Text(
            stringResource(R.string.spoof_note),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 24.dp, vertical = 12.dp),
        )
    }
}

@Composable
private fun SpoofField(labelRes: Int, value: String, hint: String, capitalize: Boolean = false, onChange: (String) -> Unit) {
    val valid = DeviceSpoof.isValidValue(value)
    OutlinedTextField(
        value = value,
        onValueChange = onChange,
        label = { Text(stringResource(labelRes)) },
        placeholder = { Text(hint, color = MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = 0.6f)) },
        supportingText = if (valid) null else ({ Text(stringResource(R.string.field_invalid_chars)) }),
        isError = !valid,
        singleLine = true,
        shape = RoundedCornerShape(16.dp),
        keyboardOptions = KeyboardOptions(
            capitalization = if (capitalize) KeyboardCapitalization.Characters else KeyboardCapitalization.None,
        ),
        modifier = Modifier.fillMaxWidth(),
    )
}
