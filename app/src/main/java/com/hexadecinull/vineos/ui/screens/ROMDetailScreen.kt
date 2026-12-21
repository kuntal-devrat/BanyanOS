package com.hexadecinull.vineos.ui.screens

import android.os.Build
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Download
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AbiCompat
import com.hexadecinull.vineos.data.models.AbiRoute
import com.hexadecinull.vineos.data.models.GuestOsPlanner
import com.hexadecinull.vineos.data.models.ROMDownloadState
import com.hexadecinull.vineos.data.models.RuntimeLayerCatalog
import com.hexadecinull.vineos.data.models.isMultiOsProfile
import com.hexadecinull.vineos.engine.banyan.TileState
import com.hexadecinull.vineos.data.models.parsedImageFormat
import com.hexadecinull.vineos.data.models.parsedOsType
import com.hexadecinull.vineos.ui.viewmodel.ROMDetailViewModel

/** Details of a ROM with download, delete and "create instance". */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ROMDetailScreen(
    romId: String,
    onBack: () -> Unit,
    onCreateInstance: (String) -> Unit,
    modifier: Modifier = Modifier,
    vm: ROMDetailViewModel = hiltViewModel(),
) {
    val uiState by vm.uiState.collectAsStateWithLifecycle()
    val hostAbis = remember { Build.SUPPORTED_ABIS.toList() }
    LaunchedEffect(romId) { vm.load(romId) }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text(uiState.rom?.displayName ?: stringResource(R.string.rom_default_title)) },
                navigationIcon = {
                    IconButton(onClick = onBack) {
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.action_back))
                    }
                },
            )
        },
        modifier = modifier,
    ) { padding ->
        val rom = uiState.rom
        if (rom == null) {
            Box(Modifier.fillMaxSize().padding(padding), contentAlignment = Alignment.Center) {
                CircularProgressIndicator()
            }
            return@Scaffold
        }

        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(20.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Text(rom.description, style = MaterialTheme.typography.bodyLarge)

            val recommendation = remember(rom.osType, hostAbis) {
                GuestOsPlanner.recommend(rom.parsedOsType, hostAbis.firstOrNull().orEmpty())
            }
            DetailRow("OS profile", rom.parsedOsType.displayLabel)
            DetailRow(
                "Recommended backend",
                if (rom.parsedOsType == com.hexadecinull.vineos.data.models.GuestOsType.ANDROID_LEGACY) {
                    "Banyan A32 JIT"
                } else {
                    recommendation.backend.badgeLabel
                },
            )
            DetailRow("Performance", recommendation.performanceLabel)
            DetailRow("Image format", rom.parsedImageFormat.displayName)
            if (rom.apiLevel > 0) {
                DetailRow(stringResource(R.string.rom_detail_android), rom.androidVersion)
                DetailRow(stringResource(R.string.rom_detail_api), rom.apiLevel.toString())
            }
            if (rom.sizeBytes > 0L) {
                DetailRow(stringResource(R.string.rom_detail_size), formatBytes(rom.sizeBytes))
            }
            DetailRow(
                stringResource(R.string.rom_detail_32bit),
                stringResource(if (rom.has32BitSupport) R.string.action_yes else R.string.action_no),
            )
            DetailRow(stringResource(R.string.rom_detail_released), rom.releaseDate)
            if (rom.sourceUrl.isNotBlank()) {
                DetailRow("Public source", rom.sourceUrl.removePrefix("https://").substringBefore('/'))
            }

            if (rom.isMultiOsProfile) {
                Surface(color = MaterialTheme.colorScheme.secondaryContainer, modifier = Modifier.fillMaxWidth()) {
                    Text(
                        recommendation.note,
                        modifier = Modifier.padding(12.dp),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSecondaryContainer,
                    )
                }
            }

            val hostSupports32Bit = remember { AbiCompat.host32bitNative() }
            val runtimeLayers = remember(rom.osType, hostSupports32Bit) {
                RuntimeLayerCatalog.layersFor(rom.parsedOsType, hostSupports32Bit)
            }
            if (runtimeLayers.isNotEmpty()) {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text("Banyan on-demand translation tiles", style = MaterialTheme.typography.labelLarge)
                    Text(
                        "Downloaded only when this OS profile needs them to keep BanyanOS small.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    runtimeLayers.forEach { layer ->
                        val tileState = uiState.tileStates[layer.id] ?: TileState.NotInstalled
                        Surface(
                            color = MaterialTheme.colorScheme.surfaceVariant,
                            shape = MaterialTheme.shapes.small,
                            modifier = Modifier.fillMaxWidth(),
                        ) {
                            Column(Modifier.padding(10.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                                Row(
                                    Modifier.fillMaxWidth(),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically,
                                ) {
                                    Text(layer.displayName, style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.SemiBold)
                                    Text(
                                        when (tileState) {
                                            TileState.BuiltIn -> "Built-in"
                                            is TileState.Installed -> "Ready (${formatBytes(tileState.bytesOnDisk)})"
                                            TileState.Verifying -> "Verifying..."
                                            is TileState.Downloading -> "${(tileState.progress * 100).toInt()}%"
                                            is TileState.Failed -> "Failed"
                                            TileState.NotInstalled -> if (layer.sizeBytes > 0L) formatBytes(layer.sizeBytes) else layer.license
                                        },
                                        style = MaterialTheme.typography.labelSmall,
                                        color = MaterialTheme.colorScheme.primary,
                                    )
                                }
                                Text(
                                    layer.role,
                                    style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                                when (tileState) {
                                    is TileState.Downloading -> LinearProgressIndicator(
                                        progress = { tileState.progress },
                                        modifier = Modifier.fillMaxWidth(),
                                    )
                                    is TileState.Failed -> Text(
                                        tileState.message,
                                        style = MaterialTheme.typography.labelSmall,
                                        color = MaterialTheme.colorScheme.error,
                                    )
                                    else -> Unit
                                }
                                val canDownload = layer.downloadUrl.isNotBlank() && !layer.downloadUrl.contains("/releases/tag/")
                                when (tileState) {
                                    is TileState.Installed -> TextButton(
                                        onClick = { vm.removeTile(layer.id) },
                                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                                    ) {
                                        Icon(Icons.Filled.Delete, contentDescription = null, modifier = Modifier.size(16.dp))
                                        Spacer(Modifier.width(4.dp))
                                        Text("Remove tile")
                                    }
                                    TileState.NotInstalled, is TileState.Failed -> if (canDownload) {
                                        TextButton(
                                            onClick = { vm.downloadTile(layer) },
                                            contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                                        ) {
                                            Icon(Icons.Filled.Download, contentDescription = null, modifier = Modifier.size(16.dp))
                                            Spacer(Modifier.width(4.dp))
                                            Text("Download tile")
                                        }
                                    }
                                    else -> Unit
                                }
                            }
                        }
                    }
                }
            }

            Column {
                Text(stringResource(R.string.rom_guest_abis), style = MaterialTheme.typography.labelLarge)
                Spacer(Modifier.height(8.dp))
                val abiPlan = remember(rom, hostAbis) { AbiCompat.planFor(rom, hostAbis, AbiCompat.host32bitNative()) }
                val hasDynarmic = uiState.tileStates["dynarmic-a32"] == TileState.BuiltIn ||
                    uiState.tileStates["dynarmic-a32"] is TileState.Installed
                rom.supportedAbis.forEach { abi ->
                    val route = abiPlan.routeOf(abi)
                    val useDynarmic = abi == AbiCompat.ARMEABI_V7A && hasDynarmic && route == AbiRoute.UNAVAILABLE
                    Row(
                        Modifier.fillMaxWidth().padding(vertical = 4.dp),
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Text(abi, style = MaterialTheme.typography.bodyMedium)
                        Text(
                            if (useDynarmic) "Dynarmic A32 JIT" else stringResource(abiRouteLabel(route)),
                            style = MaterialTheme.typography.bodyMedium,
                            fontWeight = FontWeight.SemiBold,
                            color = when {
                                useDynarmic -> MaterialTheme.colorScheme.primary
                                route == AbiRoute.NATIVE || route == AbiRoute.COMPAT32 -> MaterialTheme.colorScheme.primary
                                route == AbiRoute.BRIDGE -> MaterialTheme.colorScheme.tertiary
                                else -> MaterialTheme.colorScheme.error
                            },
                        )
                    }
                }
            }

            Spacer(Modifier.weight(1f))

            uiState.error?.let { err ->
                Surface(color = MaterialTheme.colorScheme.errorContainer, modifier = Modifier.fillMaxWidth()) {
                    Text(
                        err,
                        modifier = Modifier.padding(12.dp),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onErrorContainer,
                    )
                }
            }

            val unavailable = !rom.isMultiOsProfile && uiState.runMode == AbiCompat.RunMode.UNAVAILABLE
            when {
                unavailable -> Text(
                    stringResource(R.string.rom_incompatible_body),
                    color = MaterialTheme.colorScheme.error,
                )
                rom.requiresUserImage -> Text(
                    "Import a ${rom.parsedImageFormat.displayName} from the ROMs screen to use this profile. " +
                        "See rom/public_catalog.json for pinned public sources.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                rom.isDownloaded -> Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    if (rom.localPath != null || rom.downloadUrl.isNotBlank()) {
                        OutlinedButton(onClick = vm::delete, modifier = Modifier.weight(1f)) {
                            Icon(Icons.Filled.Delete, contentDescription = null, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(8.dp))
                            Text(stringResource(R.string.action_delete))
                        }
                    }
                    if (rom.localPath != null) {
                        Button(onClick = { onCreateInstance(rom.id) }, modifier = Modifier.weight(1f)) {
                            Text(stringResource(R.string.home_create))
                        }
                    }
                }
                uiState.progress?.state == ROMDownloadState.DOWNLOADING || uiState.progress?.state == ROMDownloadState.VERIFYING -> {
                    val pct = uiState.progress?.progressPercent ?: 0
                    LinearProgressIndicator(
                        progress = { (uiState.progress?.progressFraction ?: 0f) },
                        modifier = Modifier.fillMaxWidth(),
                    )
                    Text(
                        if (uiState.progress?.state == ROMDownloadState.VERIFYING) "Verifying SHA-256…" else stringResource(R.string.rom_downloading_pct, pct),
                        style = MaterialTheme.typography.labelSmall,
                    )
                }
                rom.downloadUrl.isNotBlank() -> Button(onClick = vm::download, modifier = Modifier.fillMaxWidth()) {
                    Icon(Icons.Filled.Download, contentDescription = null, modifier = Modifier.size(18.dp))
                    Spacer(Modifier.width(8.dp))
                    Text(stringResource(R.string.rom_download_size, formatBytes(rom.sizeBytes)))
                }
                else -> Unit
            }
        }
    }
}

@Composable
private fun DetailRow(label: String, value: String) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
        Text(label, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Text(value, fontWeight = FontWeight.Medium)
    }
}

private fun formatBytes(bytes: Long): String = when {
    bytes >= 1_073_741_824L -> "%.1f GB".format(bytes / 1_073_741_824.0)
    bytes >= 1_048_576L -> "%.0f MB".format(bytes / 1_048_576.0)
    else -> "$bytes B"
}

internal fun abiRouteLabel(route: AbiRoute): Int = when (route) {
    AbiRoute.NATIVE -> R.string.abi_route_native
    AbiRoute.COMPAT32 -> R.string.abi_route_compat32
    AbiRoute.BRIDGE -> R.string.abi_route_bridge
    AbiRoute.UNAVAILABLE -> R.string.abi_route_unavailable
}
