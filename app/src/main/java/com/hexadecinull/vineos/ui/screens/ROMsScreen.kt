package com.hexadecinull.vineos.ui.screens

import android.net.Uri
import android.os.Build
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.outlined.FileOpen
import androidx.compose.material.icons.outlined.Storage
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SnackbarHostState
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
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AbiCompat
import com.hexadecinull.vineos.data.models.AbiRoute
import com.hexadecinull.vineos.data.models.DownloadProgress
import com.hexadecinull.vineos.data.models.GuestOsType
import com.hexadecinull.vineos.data.models.ROMDownloadState
import com.hexadecinull.vineos.data.models.ROMImage
import com.hexadecinull.vineos.data.models.badgeCode
import com.hexadecinull.vineos.data.models.isMultiOsProfile
import com.hexadecinull.vineos.data.models.parsedOsType
import com.hexadecinull.vineos.data.models.runsWithoutRoot
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.theme.pressScale
import com.hexadecinull.vineos.ui.theme.staggeredEntrance

private enum class OsFilter(val label: String) {
    ALL("All"),
    ANDROID("Android"),
    ANDROID_4("Android 4"),
    WINDOWS("Windows"),
    STEAMOS("SteamOS"),
    ;

    fun matches(osType: GuestOsType): Boolean = when (this) {
        ALL -> true
        ANDROID -> osType == GuestOsType.ANDROID
        ANDROID_4 -> osType == GuestOsType.ANDROID_LEGACY
        WINDOWS -> osType == GuestOsType.WINDOWS_APP || osType == GuestOsType.WINDOWS_OS
        STEAMOS -> osType == GuestOsType.STEAMOS_CLIENT || osType == GuestOsType.STEAMOS_OS
    }
}

/** Online and imported ROMs, with their size and download state. */
@Composable
fun ROMsScreen(
    roms: List<ROMImage>,
    downloadProgress: Map<String, DownloadProgress>,
    onDownloadROM: (ROMImage) -> Unit,
    onDeleteROM: (ROMImage) -> Unit,
    onROMDetail: (ROMImage) -> Unit,
    onImportRom: (Uri) -> Unit,
    importError: String?,
    onImportErrorShown: () -> Unit,
    isLoading: Boolean,
    modifier: Modifier = Modifier,
) {
    val hostAbis = remember { Build.SUPPORTED_ABIS.toList() }
    val snackbarHostState = remember { SnackbarHostState() }
    var selectedFilter by remember { mutableStateOf(OsFilter.ALL) }
    val filteredRoms = remember(roms, selectedFilter) { roms.filter { selectedFilter.matches(it.parsedOsType) } }
    val pickRomLauncher = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri -> uri?.let(onImportRom) }

    LaunchedEffect(importError) {
        importError?.let {
            snackbarHostState.showSnackbar(it)
            onImportErrorShown()
        }
    }

    VineScaffold(
        title = stringResource(R.string.nav_roms),
        snackbarHostState = snackbarHostState,
        modifier = modifier,
        actions = {
            IconButton(onClick = { pickRomLauncher.launch(arrayOf("*/*")) }) {
                Icon(Icons.Outlined.FileOpen, contentDescription = stringResource(R.string.roms_import))
            }
        },
    ) { innerPadding ->
        when {
            isLoading -> Box(
                Modifier.fillMaxSize().padding(innerPadding),
                contentAlignment = Alignment.Center,
            ) { CircularProgressIndicator() }
            roms.isEmpty() -> ROMsEmptyState(Modifier.fillMaxSize().padding(innerPadding))
            else -> LazyColumn(
                modifier = Modifier.fillMaxSize().padding(innerPadding),
                contentPadding = PaddingValues(start = 16.dp, end = 16.dp, top = 4.dp, bottom = 24.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                item {
                    val availableFilters = remember(roms) {
                        OsFilter.entries.filter { f -> f == OsFilter.ALL || roms.any { f.matches(it.parsedOsType) } }
                    }
                    if (availableFilters.size > 1) {
                        LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            items(availableFilters) { filter ->
                                FilterChip(
                                    selected = selectedFilter == filter,
                                    onClick = { selectedFilter = filter },
                                    label = { Text(filter.label) },
                                )
                            }
                        }
                    }
                }
                item {
                    Text(
                        text = stringResource(R.string.roms_available),
                        style = MaterialTheme.typography.titleSmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp),
                    )
                }
                itemsIndexed(filteredRoms, key = { _, item -> item.id }) { index, rom ->
                    ROMCard(
                        rom = rom,
                        hostAbis = hostAbis,
                        progress = downloadProgress[rom.id],
                        onDownload = { onDownloadROM(rom) },
                        onClick = { onROMDetail(rom) },
                        modifier = Modifier.animateItem().staggeredEntrance(index, maxSteps = 6),
                    )
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ROMCard(
    rom: ROMImage,
    hostAbis: List<String>,
    progress: DownloadProgress?,
    onDownload: () -> Unit,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val runMode = remember(rom.id, hostAbis) { AbiCompat.romRunMode(rom, hostAbis, AbiCompat.host32bitNative()) }
    val abiPlan = remember(rom, hostAbis) { AbiCompat.planFor(rom, hostAbis, AbiCompat.host32bitNative()) }
    val unavailable = !rom.isMultiOsProfile && runMode == AbiCompat.RunMode.UNAVAILABLE
    val interaction = remember { MutableInteractionSource() }
    val downloading = progress?.state == ROMDownloadState.DOWNLOADING

    Surface(
        onClick = onClick,
        enabled = !unavailable,
        interactionSource = interaction,
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surfaceContainer,
        modifier = modifier
            .fillMaxWidth()
            .pressScale(interaction),
    ) {
        Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                Surface(
                    color = if (unavailable) MaterialTheme.colorScheme.surfaceVariant else MaterialTheme.colorScheme.primaryContainer,
                    shape = RoundedCornerShape(16.dp),
                    modifier = Modifier.size(54.dp),
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        Text(
                            text = rom.badgeCode,
                            style = MaterialTheme.typography.titleSmall,
                            fontWeight = FontWeight.Bold,
                            color = if (unavailable) {
                                MaterialTheme.colorScheme.onSurfaceVariant
                            } else {
                                MaterialTheme.colorScheme.onPrimaryContainer
                            },
                        )
                    }
                }
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = rom.displayName,
                        style = MaterialTheme.typography.titleMedium,
                        color = if (unavailable) MaterialTheme.colorScheme.onSurface.copy(alpha = 0.4f) else MaterialTheme.colorScheme.onSurface,
                        maxLines = 2,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Text(
                        text = if (rom.isMultiOsProfile) {
                            "${rom.parsedOsType.displayLabel} · ${rom.androidVersion}"
                        } else {
                            stringResource(R.string.roms_android_api, rom.androidVersion, rom.apiLevel)
                        },
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                AnimatedContent(
                    targetState = when {
                        unavailable -> 0
                        rom.isDownloaded -> 1
                        downloading -> 2
                        rom.downloadUrl.isBlank() || rom.requiresUserImage -> 0
                        else -> 3
                    },
                    transitionSpec = { (fadeIn() + scaleIn(initialScale = 0.6f)) togetherWith (fadeOut() + scaleOut(targetScale = 0.6f)) },
                    label = "romAction",
                ) { state ->
                    when (state) {
                        1 -> Icon(
                            Icons.Filled.CheckCircle,
                            contentDescription = stringResource(R.string.roms_downloaded),
                            tint = MaterialTheme.colorScheme.primary,
                            modifier = Modifier.size(32.dp),
                        )
                        3 -> FilledTonalIconButton(onClick = onDownload) {
                            Icon(Icons.Filled.Download, contentDescription = stringResource(R.string.roms_download, rom.displayName))
                        }
                        else -> Spacer(Modifier.size(40.dp))
                    }
                }
            }

            FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                rom.supportedAbis.forEach { abi ->
                    val route = abiPlan.routeOf(abi)
                    val useDynarmic = abi == AbiCompat.ARMEABI_V7A &&
                        rom.parsedOsType == GuestOsType.ANDROID_LEGACY &&
                        route == AbiRoute.UNAVAILABLE
                    val (container, content) = when {
                        useDynarmic -> MaterialTheme.colorScheme.primaryContainer to MaterialTheme.colorScheme.onPrimaryContainer
                        route == AbiRoute.NATIVE || route == AbiRoute.COMPAT32 ->
                            MaterialTheme.colorScheme.primaryContainer to
                                MaterialTheme.colorScheme.onPrimaryContainer
                        route == AbiRoute.BRIDGE -> MaterialTheme.colorScheme.tertiaryContainer to MaterialTheme.colorScheme.onTertiaryContainer
                        else -> MaterialTheme.colorScheme.errorContainer to MaterialTheme.colorScheme.onErrorContainer
                    }
                    val label = if (useDynarmic) "$abi: Dynarmic JIT" else stringResource(R.string.abi_chip, abi, stringResource(abiRouteLabel(route)))
                    RomChip(label, container, content)
                }
                if (rom.sizeBytes > 0L) {
                    RomChip(formatRomSize(rom.sizeBytes), MaterialTheme.colorScheme.surfaceVariant, MaterialTheme.colorScheme.onSurfaceVariant)
                }
                if (rom.isMultiOsProfile) {
                    val backendBadge = if (rom.parsedOsType == GuestOsType.ANDROID_LEGACY) {
                        "Banyan A32 JIT"
                    } else {
                        rom.parsedOsType.defaultBackend.badgeLabel
                    }
                    RomChip(
                        backendBadge,
                        MaterialTheme.colorScheme.secondaryContainer,
                        MaterialTheme.colorScheme.onSecondaryContainer,
                    )
                }
                if (rom.requiresUserImage) {
                    RomChip("Bring image", MaterialTheme.colorScheme.surfaceVariant, MaterialTheme.colorScheme.onSurfaceVariant)
                }
                if (rom.isLocal && !rom.requiresUserImage) {
                    RomChip(
                        stringResource(R.string.roms_local),
                        MaterialTheme.colorScheme.tertiaryContainer,
                        MaterialTheme.colorScheme.onTertiaryContainer,
                    )
                }
                if (rom.runsWithoutRoot) {
                    RomChip(
                        stringResource(R.string.roms_no_root),
                        MaterialTheme.colorScheme.primaryContainer,
                        MaterialTheme.colorScheme.onPrimaryContainer,
                    )
                }
                if (!rom.isMultiOsProfile && runMode == AbiCompat.RunMode.UNAVAILABLE) {
                    RomChip(
                        stringResource(R.string.roms_incompatible),
                        MaterialTheme.colorScheme.errorContainer,
                        MaterialTheme.colorScheme.onErrorContainer,
                    )
                }
            }

            AnimatedVisibility(visible = downloading) {
                if (progress != null) {
                    val animated by animateFloatAsState(progress.progressFraction, label = "romProgress")
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                            Text(
                                stringResource(R.string.roms_downloading),
                                style = MaterialTheme.typography.labelSmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                            Text(
                                "${progress.progressPercent}%",
                                style = MaterialTheme.typography.labelSmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                        LinearProgressIndicator(progress = { animated }, modifier = Modifier.fillMaxWidth())
                    }
                }
            }
        }
    }
}

private fun formatRomSize(bytes: Long): String = when {
    bytes >= 1_073_741_824L -> "%.1f GB".format(bytes / 1_073_741_824.0)
    bytes >= 1_048_576L -> "%.0f MB".format(bytes / 1_048_576.0)
    else -> "$bytes B"
}

@Composable
private fun RomChip(label: String, container: androidx.compose.ui.graphics.Color, content: androidx.compose.ui.graphics.Color) {
    Surface(color = container, shape = RoundedCornerShape(8.dp)) {
        Text(
            text = label,
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp),
            style = MaterialTheme.typography.labelMedium,
            color = content,
            maxLines = 1,
            softWrap = false,
        )
    }
}

@Composable
private fun ROMsEmptyState(modifier: Modifier = Modifier) {
    Column(
        modifier = modifier.padding(32.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        Icon(
            Icons.Outlined.Storage,
            contentDescription = null,
            modifier = Modifier.size(80.dp),
            tint = MaterialTheme.colorScheme.primary.copy(alpha = 0.5f),
        )
        Spacer(Modifier.height(20.dp))
        Text(
            stringResource(R.string.roms_empty_title),
            style = MaterialTheme.typography.headlineSmall,
            color = MaterialTheme.colorScheme.onSurface,
        )
        Spacer(Modifier.height(8.dp))
        Text(
            stringResource(R.string.roms_empty_body),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
