package com.hexadecinull.vineos.ui.screens

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.Smartphone
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Storage
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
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
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.DevicePresets
import com.hexadecinull.vineos.data.models.GpuBackend
import com.hexadecinull.vineos.data.models.ROMImage
import com.hexadecinull.vineos.domain.StorageSizing
import com.hexadecinull.vineos.ui.components.ExpandSection
import com.hexadecinull.vineos.ui.components.SectionLabel
import com.hexadecinull.vineos.ui.components.SettingsChoiceRow
import com.hexadecinull.vineos.ui.components.SettingsDivider
import com.hexadecinull.vineos.ui.components.SettingsGroup
import com.hexadecinull.vineos.ui.components.SettingsSliderRow
import com.hexadecinull.vineos.ui.components.StatPill
import com.hexadecinull.vineos.ui.components.StorageSizePicker
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.components.gpuBackendLabel
import com.hexadecinull.vineos.ui.components.offered
import com.hexadecinull.vineos.ui.components.rememberGpuSupport
import com.hexadecinull.vineos.ui.components.rememberMaxStorageMb
import com.hexadecinull.vineos.ui.theme.rememberMotion
import com.hexadecinull.vineos.ui.viewmodel.CreateInstanceState
import com.hexadecinull.vineos.ui.viewmodel.CreateInstanceViewModel
import com.hexadecinull.vineos.ui.viewmodel.CreatePreset

private val emojiChoices = listOf(
    "\uD83D\uDFE2",
    "\uD83D\uDD35",
    "\uD83D\uDFE1",
    "\uD83D\uDD34",
    "\uD83D\uDFE3",
    "\uD83E\uDDE1",
    "\u26AA",
    "\u26AB",
)

/** Name, size and options of a new instance, with presets for the common cases. */
@Composable
fun CreateInstanceScreen(
    romId: String,
    onBack: () -> Unit,
    onCreated: (String) -> Unit,
    onOpenRoms: () -> Unit,
    modifier: Modifier = Modifier,
    vm: CreateInstanceViewModel = hiltViewModel(),
) {
    val roms by vm.readyRoms.collectAsStateWithLifecycle()
    val rom by vm.rom.collectAsStateWithLifecycle()
    val name by vm.instanceName.collectAsStateWithLifecycle()
    val ram by vm.selectedRamMb.collectAsStateWithLifecycle()
    val storage by vm.selectedStorageMb.collectAsStateWithLifecycle()
    val cpuCores by vm.selectedCpuCores.collectAsStateWithLifecycle()
    val recommended by vm.recommended.collectAsStateWithLifecycle()
    val emoji by vm.selectedEmoji.collectAsStateWithLifecycle()
    val root by vm.selectedRoot.collectAsStateWithLifecycle()
    val preset by vm.selectedPreset.collectAsStateWithLifecycle()
    val gpu by vm.selectedGpu.collectAsStateWithLifecycle()
    val device by vm.selectedDevice.collectAsStateWithLifecycle()
    val allowRoot by vm.allowRootInstances.collectAsStateWithLifecycle()
    val valid by vm.isFormValid.collectAsStateWithLifecycle()
    val state by vm.state.collectAsStateWithLifecycle()
    val maxStorageMb = rememberMaxStorageMb()
    var advanced by remember { mutableStateOf(false) }
    val maxCores = remember { Runtime.getRuntime().availableProcessors().coerceIn(1, 16) }
    val ramIndex = RAM_STEPS_MB.indexOfFirst { it >= ram }.let { if (it < 0) RAM_STEPS_MB.lastIndex else it }

    LaunchedEffect(romId) { vm.start(romId) }
    LaunchedEffect(state) {
        val s = state
        if (s is CreateInstanceState.Success) onCreated(s.instanceId)
    }

    val creating = state is CreateInstanceState.Creating
    VineScaffold(
        title = stringResource(R.string.create_title),
        onBack = onBack,
        bottomBar = {
            Surface(color = MaterialTheme.colorScheme.surfaceContainer, tonalElevation = 0.dp) {
                Column(Modifier.fillMaxWidth().navigationBarsPadding().padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    val s = state
                    if (s is CreateInstanceState.Error) {
                        Text(
                            stringResource(s.messageRes) + (s.detail?.let { ": $it" } ?: ""),
                            color = MaterialTheme.colorScheme.error,
                            style = MaterialTheme.typography.bodyMedium,
                        )
                    }
                    if (s is CreateInstanceState.Creating) {
                        val animated by animateFloatAsState(s.progress, label = "createProgress")
                        LinearProgressIndicator(progress = { animated }, modifier = Modifier.fillMaxWidth())
                    }
                    Button(
                        onClick = { vm.createInstance() },
                        enabled = valid && !creating,
                        modifier = Modifier.fillMaxWidth().height(52.dp),
                    ) {
                        AnimatedContent(
                            targetState = creating,
                            transitionSpec = { fadeIn() togetherWith fadeOut() },
                            label = "createLabel",
                        ) { busy ->
                            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                if (busy) {
                                    CircularProgressIndicator(
                                        Modifier.size(18.dp),
                                        strokeWidth = 2.dp,
                                        color = MaterialTheme.colorScheme.onPrimary,
                                    )
                                }
                                Text(stringResource(if (busy) R.string.create_creating else R.string.create_action))
                            }
                        }
                    }
                }
            }
        },
        modifier = modifier,
    ) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(bottom = 16.dp),
        ) {
            SectionLabel(stringResource(R.string.create_section_rom))
            if (roms.isEmpty()) {
                EmptyRomCard(onOpenRoms)
            } else {
                LazyRow(
                    contentPadding = androidx.compose.foundation.layout.PaddingValues(horizontal = 16.dp),
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    items(roms, key = { it.id }) { item -> RomChoice(item, selected = rom?.id == item.id) { vm.selectRom(item) } }
                }
            }

            SectionLabel(stringResource(R.string.create_section_name))
            OutlinedTextField(
                value = name,
                onValueChange = vm::setName,
                label = { Text(stringResource(R.string.create_name_label)) },
                singleLine = true,
                shape = RoundedCornerShape(16.dp),
                modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            )

            SectionLabel(stringResource(R.string.create_section_preset))
            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                CreatePreset.entries.forEach { p ->
                    PresetCard(
                        stringResource(p.labelRes),
                        stringResource(p.descRes),
                        preset == p,
                        Modifier.weight(1f),
                    ) { vm.applyPreset(p) }
                }
            }
            Text(
                stringResource(
                    R.string.create_summary,
                    formatMemory(ram),
                    StorageSizing.format(storage),
                    if (cpuCores == 0) stringResource(R.string.cpu_auto) else stringResource(R.string.cpu_cores, cpuCores),
                ),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 24.dp, vertical = 10.dp),
            )

            AdvancedHeader(expanded = advanced) { advanced = !advanced }
            ExpandSection(visible = advanced) {
                Column {
                    SettingsGroup {
                        Column(Modifier.padding(16.dp)) {
                            Text(stringResource(R.string.create_icon), style = MaterialTheme.typography.labelLarge)
                            Spacer(Modifier.height(8.dp))
                            LazyRow(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                items(emojiChoices) { choice ->
                                    val selected = choice == emoji
                                    Surface(
                                        onClick = { vm.selectedEmoji.value = choice },
                                        shape = CircleShape,
                                        color = if (selected) {
                                            MaterialTheme.colorScheme.primaryContainer
                                        } else {
                                            MaterialTheme.colorScheme.surfaceVariant
                                        },
                                        modifier = Modifier.size(48.dp),
                                    ) {
                                        Box(contentAlignment = Alignment.Center) {
                                            Text(choice, style = MaterialTheme.typography.titleLarge)
                                        }
                                    }
                                }
                            }
                        }
                        SettingsDivider()
                        SettingsSliderRow(
                            icon = Icons.Filled.Memory,
                            title = stringResource(R.string.default_ram),
                            valueLabel = formatMemory(RAM_STEPS_MB[ramIndex]),
                            value = ramIndex.toFloat(),
                            range = 0f..RAM_STEPS_MB.lastIndex.toFloat(),
                            steps = RAM_STEPS_MB.size - 2,
                            onValueChange = { v -> vm.selectedRamMb.value = RAM_STEPS_MB[v.toInt().coerceIn(0, RAM_STEPS_MB.lastIndex)] },
                        )
                        recommended?.let { (recRam, recCores) ->
                            val cores = stringResource(R.string.cpu_cores, recCores)
                            RecommendedRow(
                                text = stringResource(R.string.create_recommended, formatMemory(recRam), cores),
                                applied = ram == recRam && cpuCores == recCores,
                                onUse = { vm.useRecommended() },
                            )
                        }
                        SettingsDivider()
                        Column(Modifier.padding(horizontal = 20.dp, vertical = 14.dp)) {
                            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                                    com.hexadecinull.vineos.ui.components.IconBadge(Icons.Filled.Storage)
                                    Text(stringResource(R.string.default_storage), style = MaterialTheme.typography.titleMedium)
                                }
                                Text(
                                    StorageSizing.format(storage),
                                    style = MaterialTheme.typography.titleMedium,
                                    color = MaterialTheme.colorScheme.primary,
                                )
                            }
                            Spacer(Modifier.height(8.dp))
                            StorageSizePicker(valueMb = storage, maxMb = maxStorageMb, onValueChange = { vm.selectedStorageMb.value = it })
                        }
                        SettingsDivider()
                        SettingsChoiceRow(
                            icon = Icons.Filled.Speed,
                            title = stringResource(R.string.default_cpu),
                            options = (0..maxCores).toList(),
                            selected = cpuCores.coerceIn(0, maxCores),
                            label = { if (it == 0) stringResource(R.string.cpu_auto) else stringResource(R.string.cpu_cores, it) },
                            onSelected = { vm.selectedCpuCores.value = it },
                        )
                        SettingsDivider()
                        SettingsChoiceRow(
                            icon = Icons.Filled.Tune,
                            title = stringResource(R.string.graphics_backend),
                            options = listOf<GpuBackend?>(null) + rememberGpuSupport().offered(),
                            selected = gpu,
                            label = { if (it == null) stringResource(R.string.create_use_default) else gpuBackendLabel(it) },
                            description = { it?.let { g -> stringResource(g.descRes) } },
                            onSelected = { vm.selectedGpu.value = it },
                        )
                        SettingsDivider()
                        SettingsChoiceRow(
                            icon = Icons.Filled.Smartphone,
                            title = stringResource(R.string.spoof_identity),
                            options = listOf<com.hexadecinull.vineos.data.models.DevicePreset?>(null) + DevicePresets.all,
                            selected = device,
                            label = { it?.label ?: stringResource(R.string.spoof_real_device) },
                            onSelected = { vm.selectedDevice.value = it },
                        )
                        if (allowRoot) {
                            SettingsDivider()
                            Row(
                                Modifier
                                    .fillMaxWidth()
                                    .clickable { vm.selectedRoot.value = !root }
                                    .padding(horizontal = 20.dp, vertical = 14.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Column(Modifier.weight(1f)) {
                                    Text(stringResource(R.string.create_enable_root), style = MaterialTheme.typography.titleMedium)
                                    Text(
                                        stringResource(R.string.create_enable_root_desc),
                                        style = MaterialTheme.typography.bodyMedium,
                                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    )
                                }
                                Switch(checked = root, onCheckedChange = null)
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun RecommendedRow(text: String, applied: Boolean, onUse: () -> Unit) {
    Row(
        modifier = Modifier.fillMaxWidth().padding(start = 20.dp, end = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Text(
            text,
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.weight(1f),
        )
        TextButton(onClick = onUse, enabled = !applied) { Text(stringResource(R.string.action_apply)) }
    }
}

@Composable
private fun AdvancedHeader(expanded: Boolean, onClick: () -> Unit) {
    val motion = rememberMotion()
    val rotation by animateFloatAsState(if (expanded) 180f else 0f, motion.springSpec(), label = "advRotation")
    Row(
        Modifier
            .fillMaxWidth()
            .clickable(onClick = onClick)
            .padding(horizontal = 24.dp, vertical = 14.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(stringResource(R.string.create_advanced), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
        Icon(Icons.Filled.ExpandMore, contentDescription = null, modifier = Modifier.rotate(rotation))
    }
}

@Composable
private fun EmptyRomCard(onOpenRoms: () -> Unit) {
    Surface(
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surfaceContainer,
        modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp),
    ) {
        Column(Modifier.padding(20.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text(stringResource(R.string.create_no_rom_title), style = MaterialTheme.typography.titleMedium)
            Text(
                stringResource(R.string.create_no_rom_body),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            FilledTonalButton(onClick = onOpenRoms) { Text(stringResource(R.string.create_get_rom)) }
        }
    }
}

@Composable
private fun RomChoice(rom: ROMImage, selected: Boolean, onClick: () -> Unit) {
    val motion = rememberMotion()
    val container by animateColorAsState(
        if (selected) MaterialTheme.colorScheme.primaryContainer else MaterialTheme.colorScheme.surfaceContainer,
        motion.tweenSpec(240),
        label = "romBg",
    )
    Surface(onClick = onClick, shape = RoundedCornerShape(20.dp), color = container, modifier = Modifier.width(210.dp)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(rom.displayName, style = MaterialTheme.typography.titleMedium, maxLines = 2)
            Text("API ${rom.apiLevel}", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                rom.supportedAbis.take(2).forEach { StatPill(it) }
            }
        }
    }
}

@Composable
private fun PresetCard(title: String, subtitle: String, selected: Boolean, modifier: Modifier, onClick: () -> Unit) {
    val motion = rememberMotion()
    val container by animateColorAsState(
        if (selected) MaterialTheme.colorScheme.primaryContainer else MaterialTheme.colorScheme.surfaceContainer,
        motion.tweenSpec(240),
        label = "presetBg",
    )
    Surface(onClick = onClick, shape = RoundedCornerShape(20.dp), color = container, modifier = modifier) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            Text(
                title,
                style = MaterialTheme.typography.titleSmall,
                color = if (selected) MaterialTheme.colorScheme.onPrimaryContainer else MaterialTheme.colorScheme.onSurface,
            )
            Text(subtitle, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}
