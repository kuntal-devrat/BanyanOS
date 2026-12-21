package com.hexadecinull.vineos.ui.screens

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.content.pm.ActivityInfo
import android.content.pm.PackageManager
import android.os.Build
import android.view.Display
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.ContextCompat
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.CreateNewFolder
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.Folder
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.automirrored.filled.InsertDriveFile
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.LockOpen
import androidx.compose.material.icons.filled.MoreHoriz
import androidx.compose.material.icons.filled.PowerSettingsNew
import androidx.compose.material.icons.filled.Square
import androidx.compose.material.icons.filled.SystemUpdateAlt
import androidx.compose.material.icons.filled.Upload
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.FloatingActionButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import com.hexadecinull.vineos.ui.viewmodel.GuestFileEntry
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.NavButtonsMode
import com.hexadecinull.vineos.data.models.ScreenFit
import com.hexadecinull.vineos.data.models.VMStatus
import com.hexadecinull.vineos.domain.DisplayStats
import com.hexadecinull.vineos.helper.GuestProtocol
import com.hexadecinull.vineos.helper.TouchPoint
import com.hexadecinull.vineos.ui.viewmodel.VMDisplayViewModel
import kotlinx.coroutines.delay

private const val CONTROLS_TIMEOUT_MS = 4000L

/** The running guest. A SurfaceView shows the frames, touches are sent to the guest. */
@Composable
fun VMDisplayScreen(
    instanceId: String,
    onBack: () -> Unit,
    onOpenLogs: () -> Unit,
    modifier: Modifier = Modifier,
    vm: VMDisplayViewModel = hiltViewModel(),
) {
    val navButtons by vm.navButtons.collectAsStateWithLifecycle()
    val screenFit by vm.screenFit.collectAsStateWithLifecycle()
    val avoidCutout by vm.avoidCutout.collectAsStateWithLifecycle()

    ImmersiveEffect(lockPortrait = true, lockLandscape = false)

    DisposableEffect(instanceId) {
        vm.attach(instanceId)
        onDispose { vm.detach() }
    }

    var controlsVisible by remember { mutableStateOf(false) }
    var controlsLocked by remember { mutableStateOf(false) }
    LaunchedEffect(navButtons) { controlsVisible = navButtons == NavButtonsMode.ALWAYS }
    LaunchedEffect(controlsVisible, navButtons, controlsLocked) {
        if (controlsVisible && navButtons != NavButtonsMode.ALWAYS && !controlsLocked) {
            delay(CONTROLS_TIMEOUT_MS)
            controlsVisible = false
        }
    }

    BackHandler(enabled = vm.isActive) { vm.pressBack() }

    val guestAspect = if (vm.guestWidth > 0 && vm.guestHeight > 0) vm.guestWidth.toFloat() / vm.guestHeight else 9f / 16f

    var showDebugLog by remember { mutableStateOf(false) }
    var showFiles by remember { mutableStateOf(false) }
    var pendingExport by remember { mutableStateOf<GuestFileEntry?>(null) }
    val ctx = LocalView.current.context
    val camPermLauncher = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { }
    val importLauncher = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
        if (uris.isNotEmpty()) vm.importGuestFiles(uris)
    }
    val exportLauncher = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("*/*")) { uri ->
        val entry = pendingExport
        pendingExport = null
        if (uri != null && entry != null) vm.exportGuestFile(entry, uri)
    }
    LaunchedEffect(instanceId) {
        if (ContextCompat.checkSelfPermission(ctx, Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            camPermLauncher.launch(Manifest.permission.CAMERA)
        }
    }
    val useBottomBar = navButtons == NavButtonsMode.BOTTOM_BAR

    Column(
        modifier = modifier
            .fillMaxSize()
            .background(Color.Black),
    ) {
        Box(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .pointerInput(Unit) {
                    // Global 3-finger gesture at Initial pass so controls work on both boot screen and live SurfaceView.
                    awaitEachGesture {
                        var triggered = false
                        while (true) {
                            val event = awaitPointerEvent(PointerEventPass.Initial)
                            val pressedCount = event.changes.count { it.pressed }
                            if (!triggered && pressedCount >= 3) {
                                triggered = true
                                controlsVisible = true
                            }
                            if (pressedCount == 0) break
                        }
                    }
                },
        ) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .then(if (avoidCutout) Modifier.windowInsetsPadding(WindowInsets.displayCutout) else Modifier),
                contentAlignment = Alignment.Center,
            ) {
                val frame = vm.vncFrame
                if (vm.isConsoleMode) {
                    Box(
                        modifier = Modifier.fillMaxSize(),
                        contentAlignment = Alignment.Center,
                    ) {
                        // Zero-copy fb0 -> ANativeWindow/SurfaceView respecting ScreenFit setting.
                        GuestSurface(
                            onSurfaceReady = vm::onSurfaceReady,
                            onSurfaceDestroyed = vm::onSurfaceDestroyed,
                            onTouch = vm::onTouch,
                            onThreeFingerTouch = { controlsVisible = true },
                            modifier = if (screenFit == ScreenFit.KEEP_ASPECT) Modifier.aspectRatio(guestAspect) else Modifier.fillMaxSize(),
                        )
                        if (!vm.hasFbPixels && !showDebugLog) {
                            BanyanBootScreen(
                                title = vm.instanceName.ifBlank { "Android 4.4.2 KitKat" },
                                width = vm.guestWidth,
                                height = vm.guestHeight,
                                progress = vm.bootProgress,
                                stage = vm.bootStage,
                                errorLine = vm.bootError,
                                isActive = vm.isActive,
                                modifier = Modifier.fillMaxSize(),
                            )
                        } else if (showDebugLog) {
                            BanyanLogOverlay(
                                title = vm.instanceName.ifBlank { "Android 4.4.2 KitKat" },
                                output = vm.consoleText,
                                onClose = { showDebugLog = false },
                                modifier = Modifier.fillMaxSize(),
                            )
                        }
                    }
            } else if (vm.isVncMode && frame != null) {
                var lastX = 0.5f
                var lastY = 0.5f
                fun mapToGuest(posX: Float, posY: Float, viewW: Int, viewH: Int): Pair<Float, Float>? {
                    val fw = frame.width.toFloat().coerceAtLeast(1f)
                    val fh = frame.height.toFloat().coerceAtLeast(1f)
                    val vw = viewW.toFloat().coerceAtLeast(1f)
                    val vh = viewH.toFloat().coerceAtLeast(1f)
                    val scale = minOf(vw / fw, vh / fh)
                    val dw = fw * scale
                    val dh = fh * scale
                    val left = (vw - dw) / 2f
                    val top = (vh - dh) / 2f
                    val nx = ((posX - left) / dw)
                    val ny = ((posY - top) / dh)
                    if (nx !in 0f..1f || ny !in 0f..1f) return null
                    return nx to ny
                }
                Image(
                    bitmap = frame,
                    contentDescription = vm.instanceName,
                    contentScale = ContentScale.Fit,
                    modifier = Modifier
                        .fillMaxSize()
                        .pointerInput(Unit) {
                            awaitEachGesture {
                                while (true) {
                                    val event = awaitPointerEvent(PointerEventPass.Initial)
                                    val pressedCount = event.changes.count { it.pressed }
                                    if (pressedCount >= 3) {
                                        controlsVisible = true
                                    }
                                    if (pressedCount == 0) break
                                }
                            }
                        }
                        .pointerInput(frame.width, frame.height) {
                            detectTapGestures { offset ->
                                val mapped = mapToGuest(offset.x, offset.y, size.width, size.height) ?: return@detectTapGestures
                                lastX = mapped.first
                                lastY = mapped.second
                                vm.onVncPointer(lastX, lastY, true)
                                vm.onVncPointer(lastX, lastY, false)
                            }
                        }
                        .pointerInput(frame.width, frame.height) {
                            detectDragGestures(
                                onDragEnd = { vm.onVncPointer(lastX, lastY, false) },
                                onDragCancel = { vm.onVncPointer(lastX, lastY, false) },
                            ) { change, _ ->
                                val mapped = mapToGuest(change.position.x, change.position.y, size.width, size.height) ?: return@detectDragGestures
                                lastX = mapped.first
                                lastY = mapped.second
                                vm.onVncPointer(lastX, lastY, true)
                            }
                        },
                )
            } else {
                GuestSurface(
                    onSurfaceReady = vm::onSurfaceReady,
                    onSurfaceDestroyed = vm::onSurfaceDestroyed,
                    onTouch = vm::onTouch,
                    onThreeFingerTouch = { controlsVisible = true },
                    modifier = if (screenFit == ScreenFit.KEEP_ASPECT) Modifier.aspectRatio(guestAspect) else Modifier.fillMaxSize(),
                )
            }
        }

        vm.stats?.let { stats ->
            StatsOverlay(
                stats,
                Modifier
                    .align(Alignment.TopStart)
                    .windowInsetsPadding(WindowInsets.displayCutout)
                    .padding(8.dp),
            )
        }

        if (navButtons == NavButtonsMode.AUTO_HIDE && !controlsVisible) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .padding(top = 6.dp)
                    .clickable { controlsVisible = true }
                    .padding(horizontal = 24.dp, vertical = 8.dp),
            ) {
                Box(
                    modifier = Modifier
                        .width(44.dp)
                        .height(5.dp)
                        .background(Color.White.copy(alpha = 0.4f), RoundedCornerShape(50)),
                )
            }
        }

        if (vm.isVncMode && vm.hasFrame && vm.isActive && !controlsVisible) {
            Text(
                text = "Keys",
                color = Color.White,
                fontSize = 12.sp,
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .windowInsetsPadding(WindowInsets.displayCutout)
                    .padding(12.dp)
                    .background(Color.Black.copy(alpha = 0.55f), RoundedCornerShape(12.dp))
                    .clickable { controlsVisible = true }
                    .padding(horizontal = 12.dp, vertical = 6.dp),
            )
        }

        androidx.compose.animation.AnimatedVisibility(
            visible = controlsVisible && vm.isActive,
            enter = fadeIn(),
            exit = fadeOut(),
            modifier = Modifier.align(Alignment.BottomCenter),
        ) {
            Column(
                horizontalAlignment = Alignment.CenterHorizontally,
                modifier = Modifier.padding(bottom = 24.dp),
            ) {
                if (vm.isVncMode) {
                    Row(
                        modifier = Modifier
                            .padding(bottom = 8.dp)
                            .background(Color.Black.copy(alpha = 0.72f), RoundedCornerShape(20.dp))
                            .padding(horizontal = 8.dp, vertical = 4.dp),
                    ) {
                        val keys = listOf(
                            Triple("↑", 0xFF52, 0xC8),
                            Triple("↓", 0xFF54, 0xD0),
                            Triple("←", 0xFF51, 0xCB),
                            Triple("→", 0xFF53, 0xCD),
                            Triple("Tab", 0xFF09, 0x0F),
                            Triple("Esc", 0xFF1B, 0x01),
                            Triple("Enter", 0xFF0D, 0x1C),
                        )
                        keys.forEach { (label, sym, xt) ->
                            Text(
                                text = label,
                                color = Color.White,
                                fontSize = 13.sp,
                                modifier = Modifier
                                    .clickable { vm.onVncKey(sym, xt) }
                                    .padding(horizontal = 10.dp, vertical = 8.dp),
                            )
                        }
                    }
                }
                if (vm.isConsoleMode) {
                    Row(
                        modifier = Modifier
                            .padding(bottom = 8.dp)
                            .background(Color.Black.copy(alpha = 0.72f), RoundedCornerShape(20.dp))
                            .padding(horizontal = 12.dp, vertical = 6.dp),
                    ) {
                        Text(
                            text = if (showDebugLog) "Hide Boot Log" else "Boot Log",
                            color = Color.White,
                            fontSize = 13.sp,
                            modifier = Modifier
                                .clickable { showDebugLog = !showDebugLog }
                                .padding(horizontal = 8.dp, vertical = 4.dp),
                        )
                        Spacer(Modifier.width(8.dp))
                        Text(
                            text = "Files",
                            color = Color(0xFF9BE564),
                            fontSize = 13.sp,
                            modifier = Modifier
                                .clickable {
                                    vm.refreshGuestFiles("")
                                    showFiles = true
                                }
                                .padding(horizontal = 8.dp, vertical = 4.dp),
                        )
                    }
                }
                GuestControls(
                    onBack = vm::pressBack,
                    onHome = vm::pressHome,
                    onRecents = vm::pressRecents,
                    onExit = onBack,
                    onStop = {
                        vm.stopInstance()
                        onBack()
                    },
                    locked = controlsLocked,
                    onToggleLock = { controlsLocked = !controlsLocked },
                )
            }
        }

        StatusOverlay(
            visible = !vm.hasFrame || !vm.isActive,
            name = vm.instanceName,
            status = vm.status,
            error = vm.errorText,
            showHint = navButtons == NavButtonsMode.HIDDEN,
            onClose = onBack,
            onOpenLogs = onOpenLogs,
        )
        if (showFiles) {
            BanyanFilesOverlay(
                path = vm.fileBrowserPath,
                entries = vm.fileBrowserEntries,
                message = vm.fileBrowserMessage,
                busy = vm.fileBrowserBusy,
                onDismissMessage = vm::clearFileBrowserMessage,
                onOpenFolder = { vm.refreshGuestFiles(it) },
                onUp = vm::openGuestParentDir,
                onImport = { importLauncher.launch(arrayOf("*/*")) },
                onExport = { entry ->
                    pendingExport = entry
                    exportLauncher.launch(entry.name)
                },
                onCreateFolder = vm::createGuestFolder,
                onInstallApk = vm::installGuestApk,
                onDelete = vm::deleteGuestEntry,
                onClose = { showFiles = false },
                modifier = Modifier.fillMaxSize(),
            )
        }
        }
        if (useBottomBar && vm.isActive) {
            AndroidThreeButtonNavBar(
                onBack = vm::pressBack,
                onHome = vm::pressHome,
                onRecents = vm::pressRecents,
                onMore = { controlsVisible = !controlsVisible },
            )
        }
    }
}

@Composable
private fun StatsOverlay(stats: DisplayStats, modifier: Modifier = Modifier) {
    val text = buildString {
        append(stats.presenter?.label ?: "-")
        append("  ").append(stats.drawnFps).append(" fps")
        append("\nguest ").append(stats.guestFps).append(" fps")
        append("\n").append(stats.width).append('x').append(stats.height)
    }
    Text(
        text = text,
        color = Color.White,
        fontFamily = FontFamily.Monospace,
        fontSize = 11.sp,
        lineHeight = 14.sp,
        modifier = modifier
            .background(Color.Black.copy(alpha = 0.55f), RoundedCornerShape(8.dp))
            .padding(horizontal = 8.dp, vertical = 4.dp),
    )
}

@Composable
private fun StatusOverlay(
    visible: Boolean,
    name: String,
    status: VMStatus,
    error: String?,
    showHint: Boolean,
    onClose: () -> Unit,
    onOpenLogs: () -> Unit,
) {
    if (!visible) return
    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.9f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = Modifier.padding(32.dp)) {
            val failed = status == VMStatus.ERROR
            val stopped = status == VMStatus.STOPPED
            Text(
                text = when {
                    failed -> stringResource(
                        R.string.display_could_not_start,
                        name.ifBlank { stringResource(R.string.display_the_instance) },
                    )
                    stopped -> stringResource(R.string.display_not_running, name.ifBlank { stringResource(R.string.display_the_instance) })
                    else -> stringResource(R.string.display_starting, name.ifBlank { stringResource(R.string.display_the_instance) })
                },
                style = MaterialTheme.typography.titleMedium,
                color = Color.White,
                textAlign = TextAlign.Center,
            )
            if (failed && !error.isNullOrBlank()) {
                Spacer(Modifier.height(12.dp))
                Text(
                    error,
                    style = MaterialTheme.typography.bodyMedium,
                    color = Color.White.copy(alpha = 0.75f),
                    textAlign = TextAlign.Center
                )
            }
            if (failed || stopped) {
                Spacer(Modifier.height(20.dp))
                Row {
                    Button(onClick = onClose) { Text(stringResource(R.string.display_back)) }
                    if (failed) {
                        Spacer(Modifier.width(12.dp))
                        OutlinedButton(onClick = onOpenLogs) { Text(stringResource(R.string.display_view_logs)) }
                    }
                }
            } else if (showHint) {
                Spacer(Modifier.height(16.dp))
                Text(
                    stringResource(R.string.display_hint),
                    style = MaterialTheme.typography.bodySmall,
                    color = Color.White.copy(alpha = 0.6f),
                    textAlign = TextAlign.Center,
                )
            }
        }
    }
}

@Composable
private fun BanyanBootScreen(
    title: String,
    width: Int,
    height: Int,
    progress: Float,
    stage: String,
    errorLine: String?,
    isActive: Boolean,
    modifier: Modifier = Modifier,
) {
    val isLollipop = title.contains("5.") || title.contains("Lollipop", ignoreCase = true)
    val animatedProgress by androidx.compose.animation.core.animateFloatAsState(
        targetValue = progress.coerceIn(0f, 1f),
        label = "boot_progress",
    )
    val infinite = androidx.compose.animation.core.rememberInfiniteTransition(label = "boot_anim")
    val shimmerX by infinite.animateFloat(
        initialValue = -220f,
        targetValue = 520f,
        animationSpec = androidx.compose.animation.core.infiniteRepeatable(
            animation = androidx.compose.animation.core.tween(durationMillis = 1600, easing = androidx.compose.animation.core.LinearEasing),
            repeatMode = androidx.compose.animation.core.RepeatMode.Restart,
        ),
        label = "boot_shimmer",
    )
    val badgePulse by infinite.animateFloat(
        initialValue = 0.85f,
        targetValue = 1.0f,
        animationSpec = androidx.compose.animation.core.infiniteRepeatable(
            animation = androidx.compose.animation.core.tween(durationMillis = 900),
            repeatMode = androidx.compose.animation.core.RepeatMode.Reverse,
        ),
        label = "boot_badge_pulse",
    )
    val dotPhase by infinite.animateFloat(
        initialValue = 0f,
        targetValue = (Math.PI * 2.0).toFloat(),
        animationSpec = androidx.compose.animation.core.infiniteRepeatable(
            animation = androidx.compose.animation.core.tween(durationMillis = 1100, easing = androidx.compose.animation.core.LinearEasing),
            repeatMode = androidx.compose.animation.core.RepeatMode.Restart,
        ),
        label = "lollipop_dots",
    )
    val accentColor = if (isLollipop) Color(0xFF4FC3F7) else Color(0xFF9BE564)
    val shimmerBrush = androidx.compose.ui.graphics.Brush.linearGradient(
        colors = if (isActive) {
            if (isLollipop) {
                listOf(Color(0xFF263238), Color(0xFFFFFFFF), Color(0xFF4FC3F7), Color(0xFFF06292), Color(0xFFFFFFFF), Color(0xFF263238))
            } else {
                listOf(Color(0xFF4A4A4A), Color(0xFFFFFFFF), Color(0xFF9BE564), Color(0xFFFFFFFF), Color(0xFF4A4A4A))
            }
        } else {
            listOf(Color.White.copy(alpha = 0.55f), Color.White.copy(alpha = 0.55f))
        },
        start = androidx.compose.ui.geometry.Offset(shimmerX - 180f, 0f),
        end = androidx.compose.ui.geometry.Offset(shimmerX + 180f, 0f),
    )
    val percent = (animatedProgress * 100f).toInt().coerceIn(0, 100)
    Box(
        modifier = modifier
            .background(Color.Black)
            .windowInsetsPadding(WindowInsets.displayCutout),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            horizontalAlignment = Alignment.CenterHorizontally,
            modifier = Modifier.padding(horizontal = 32.dp),
        ) {
            if (isLollipop) {
                // Android 5.1.1 Lollipop Material badge (swirl ring + lollipop stick).
                Box(
                    modifier = Modifier
                        .size(84.dp)
                        .background(
                            brush = androidx.compose.ui.graphics.Brush.sweepGradient(
                                listOf(Color(0xFFFF4081), Color(0xFF40C4FF), Color(0xFFFFD740), Color(0xFF69F0AE), Color(0xFFFF4081)),
                            ),
                            shape = CircleShape,
                        )
                        .padding(5.dp)
                        .background(Color(0xFF101820), CircleShape),
                    contentAlignment = Alignment.Center,
                ) {
                    Text(
                        text = "5.1",
                        color = Color.White,
                        fontSize = 26.sp,
                        fontFamily = FontFamily.SansSerif,
                        fontWeight = androidx.compose.ui.text.font.FontWeight.Medium,
                    )
                }
                Spacer(Modifier.height(14.dp))
                // Classic Material 4-dot bouncing loader (Lollipop boot animation).
                Row(
                    horizontalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(10.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.height(26.dp),
                ) {
                    val dotColors = listOf(Color(0xFF4285F4), Color(0xFFEA4335), Color(0xFFFBBC05), Color(0xFF34A853))
                    dotColors.forEachIndexed { idx, col ->
                        val wave = kotlin.math.sin(dotPhase.toDouble() - idx * 0.85).toFloat()
                        val sz = (9f + 4.5f * ((wave + 1f) * 0.5f)).dp
                        Box(
                            modifier = Modifier
                                .size(sz)
                                .background(if (isActive) col else col.copy(alpha = 0.4f), CircleShape),
                        )
                    }
                }
            } else {
                Box(
                    modifier = Modifier
                        .size(72.dp)
                        .background(Color(0xFF1A2A1A).copy(alpha = badgePulse), CircleShape),
                    contentAlignment = Alignment.Center,
                ) {
                    Text(
                        text = "4.4",
                        color = Color(0xFF9BE564).copy(alpha = badgePulse),
                        fontSize = 24.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
            }
            Spacer(Modifier.height(20.dp))
            Text(
                text = "android",
                style = androidx.compose.ui.text.TextStyle(
                    brush = shimmerBrush,
                    fontSize = 42.sp,
                    fontWeight = androidx.compose.ui.text.font.FontWeight.Light,
                    fontFamily = FontFamily.SansSerif,
                    letterSpacing = 3.sp,
                ),
            )
            Spacer(Modifier.height(8.dp))
            Text(
                text = "$title  •  ${width}×${height}",
                color = Color.White.copy(alpha = 0.55f),
                fontSize = 12.sp,
            )
            Spacer(Modifier.height(24.dp))
            androidx.compose.material3.LinearProgressIndicator(
                progress = { animatedProgress },
                color = if (errorLine != null) Color(0xFFFFB74D) else accentColor,
                trackColor = Color.White.copy(alpha = 0.14f),
                modifier = Modifier
                    .width(220.dp)
                    .height(5.dp),
            )
            Spacer(Modifier.height(10.dp))
            Text(
                text = if (isActive) "$percent%  •  $stage" else "Stopped",
                color = Color.White.copy(alpha = 0.78f),
                fontSize = 11.sp,
                fontFamily = FontFamily.Monospace,
                textAlign = TextAlign.Center,
                maxLines = 2,
            )
            if (errorLine != null) {
                Spacer(Modifier.height(8.dp))
                Text(
                    text = errorLine,
                    color = Color(0xFFFFB74D),
                    fontSize = 10.sp,
                    fontFamily = FontFamily.Monospace,
                    textAlign = TextAlign.Center,
                    maxLines = 2,
                )
            }
        }
    }
}

@Composable
private fun BanyanFilesOverlay(
    path: String,
    entries: List<GuestFileEntry>,
    message: String?,
    busy: Boolean,
    onDismissMessage: () -> Unit,
    onOpenFolder: (String) -> Unit,
    onUp: () -> Unit,
    onImport: () -> Unit,
    onExport: (GuestFileEntry) -> Unit,
    onCreateFolder: (String) -> Unit,
    onInstallApk: (GuestFileEntry) -> Unit,
    onDelete: (GuestFileEntry) -> Unit,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
) {
    var showNewFolder by remember { mutableStateOf(false) }
    var folderName by remember { mutableStateOf("") }

    Column(
        modifier = modifier
            .background(Color(0xF50B100B))
            .windowInsetsPadding(WindowInsets.displayCutout)
            .padding(14.dp),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(Color(0xFF162216), RoundedCornerShape(12.dp))
                .padding(horizontal = 12.dp, vertical = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            IconButton(
                onClick = { if (path.isEmpty()) onClose() else onUp() },
                modifier = Modifier.size(32.dp),
            ) {
                Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "Back", tint = Color.White)
            }
            Spacer(Modifier.width(8.dp))
            Column(modifier = Modifier.weight(1f)) {
                Text(
                    text = "Instance Files",
                    color = Color(0xFF9BE564),
                    fontSize = 14.sp,
                )
                Text(
                    text = if (path.isEmpty()) "/sdcard" else "/sdcard/$path",
                    color = Color.White.copy(alpha = 0.7f),
                    fontSize = 11.sp,
                    fontFamily = FontFamily.Monospace,
                    maxLines = 1,
                )
            }
            IconButton(onClick = { showNewFolder = true }, modifier = Modifier.size(34.dp)) {
                Icon(Icons.Filled.CreateNewFolder, contentDescription = "New folder", tint = Color.White)
            }
            IconButton(onClick = onImport, enabled = !busy, modifier = Modifier.size(34.dp)) {
                Icon(Icons.Filled.Upload, contentDescription = "Import", tint = Color(0xFF9BE564))
            }
            IconButton(onClick = onClose, modifier = Modifier.size(34.dp)) {
                Icon(Icons.Filled.Close, contentDescription = "Close", tint = Color.White)
            }
        }
        if (message != null) {
            Spacer(Modifier.height(6.dp))
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .background(Color(0xFF1F331F), RoundedCornerShape(8.dp))
                    .clickable(onClick = onDismissMessage)
                    .padding(horizontal = 10.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(
                    text = message,
                    color = Color(0xFFCEEEB6),
                    fontSize = 12.sp,
                    modifier = Modifier.weight(1f),
                )
                Text("OK", color = Color(0xFF9BE564), fontSize = 11.sp)
            }
        }
        Spacer(Modifier.height(8.dp))
        Column(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState()),
        ) {
            if (entries.isEmpty()) {
                Text(
                    text = "Empty folder — tap the upload icon above to import files from your phone.",
                    color = Color.White.copy(alpha = 0.55f),
                    fontSize = 13.sp,
                    modifier = Modifier.padding(16.dp),
                )
            } else {
                entries.forEach { entry ->
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clickable { if (entry.isDirectory) onOpenFolder(entry.relativePath) else onExport(entry) }
                            .padding(horizontal = 8.dp, vertical = 10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Icon(
                            if (entry.isDirectory) Icons.Filled.Folder else Icons.AutoMirrored.Filled.InsertDriveFile,
                            contentDescription = null,
                            tint = if (entry.isDirectory) Color(0xFF9BE564) else Color.White.copy(alpha = 0.8f),
                            modifier = Modifier.size(22.dp),
                        )
                        Spacer(Modifier.width(10.dp))
                        Column(modifier = Modifier.weight(1f)) {
                            Text(entry.name, color = Color.White, fontSize = 14.sp, maxLines = 1)
                            if (!entry.isDirectory) {
                                Text(
                                    formatGuestFileSize(entry.sizeBytes),
                                    color = Color.White.copy(alpha = 0.55f),
                                    fontSize = 11.sp,
                                    fontFamily = FontFamily.Monospace,
                                )
                            }
                        }
                        if (!entry.isDirectory && entry.name.endsWith(".apk", ignoreCase = true)) {
                            IconButton(
                                onClick = { onInstallApk(entry) },
                                enabled = !busy,
                                modifier = Modifier.size(34.dp),
                            ) {
                                Icon(Icons.Filled.SystemUpdateAlt, contentDescription = "Install APK", tint = Color(0xFF9BE564))
                            }
                        }
                        if (!entry.isDirectory) {
                            IconButton(onClick = { onExport(entry) }, modifier = Modifier.size(34.dp)) {
                                Icon(Icons.Filled.Download, contentDescription = "Export", tint = Color(0xFF9BE564))
                            }
                        }
                        IconButton(onClick = { onDelete(entry) }, modifier = Modifier.size(34.dp)) {
                            Icon(Icons.Filled.Delete, contentDescription = "Delete", tint = Color(0xFFFF8A80))
                        }
                    }
                }
            }
        }
    }

    if (showNewFolder) {
        AlertDialog(
            onDismissRequest = { showNewFolder = false },
            title = { Text("New folder") },
            text = {
                OutlinedTextField(
                    value = folderName,
                    onValueChange = { folderName = it },
                    singleLine = true,
                    placeholder = { Text("Folder name") },
                )
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        onCreateFolder(folderName)
                        folderName = ""
                        showNewFolder = false
                    },
                ) { Text("Create") }
            },
            dismissButton = {
                TextButton(onClick = { showNewFolder = false }) { Text("Cancel") }
            },
        )
    }
}

private fun formatGuestFileSize(bytes: Long): String = when {
    bytes >= 1024L * 1024L * 1024L -> "%.1f GB".format(bytes / (1024.0 * 1024.0 * 1024.0))
    bytes >= 1024L * 1024L -> "%.1f MB".format(bytes / (1024.0 * 1024.0))
    bytes >= 1024L -> "%.1f KB".format(bytes / 1024.0)
    else -> "$bytes B"
}

@Composable
private fun BanyanLogOverlay(
    title: String,
    output: String,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val scroll = rememberScrollState()
    LaunchedEffect(output.length) {
        scroll.scrollTo(scroll.maxValue)
    }
    Column(
        modifier = modifier
            .background(Color(0xEE080C08))
            .windowInsetsPadding(WindowInsets.displayCutout)
            .padding(14.dp),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(Color(0xFF152015), RoundedCornerShape(10.dp))
                .padding(horizontal = 12.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                text = "$title — Boot Log",
                color = Color(0xFF9BE564),
                fontSize = 12.sp,
                fontFamily = FontFamily.Monospace,
                modifier = Modifier.weight(1f),
            )
            Text(
                text = "Close",
                color = Color.White,
                fontSize = 12.sp,
                modifier = Modifier
                    .clickable(onClick = onClose)
                    .padding(horizontal = 8.dp, vertical = 2.dp),
            )
        }
        Spacer(Modifier.height(8.dp))
        Text(
            text = output.ifBlank { "Waiting for boot output…" },
            color = Color(0xFFE2F5D5),
            fontSize = 12.sp,
            lineHeight = 16.sp,
            fontFamily = FontFamily.Monospace,
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .verticalScroll(scroll)
                .padding(4.dp),
        )
    }
}

@Composable
private fun ImmersiveEffect(lockPortrait: Boolean, lockLandscape: Boolean = false) {
    val view = LocalView.current
    DisposableEffect(lockPortrait, lockLandscape) {
        val activity = view.context.findActivity()
        val window = activity?.window
        val controller = window?.let { WindowCompat.getInsetsController(it, view) }
        val previousOrientation = activity?.requestedOrientation
        val previousModeId = window?.attributes?.preferredDisplayModeId ?: 0
        controller?.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        controller?.hide(WindowInsetsCompat.Type.systemBars())
        when {
            lockLandscape -> activity?.requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            lockPortrait -> activity?.requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
        }
        // Request highest available refresh rate (e.g. 120 Hz) matching the current resolution.
        if (window != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            runCatching {
                val display: Display? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    activity.display
                } else {
                    @Suppress("DEPRECATION")
                    activity.windowManager.defaultDisplay
                }
                val cur = display?.mode
                if (display != null && cur != null) {
                    val best = display.supportedModes
                        .filter { it.physicalWidth == cur.physicalWidth && it.physicalHeight == cur.physicalHeight }
                        .maxByOrNull { it.refreshRate }
                    if (best != null && best.modeId != previousModeId) {
                        val lp = window.attributes
                        lp.preferredDisplayModeId = best.modeId
                        window.attributes = lp
                    }
                }
            }
        }
        onDispose {
            controller?.show(WindowInsetsCompat.Type.systemBars())
            if (window != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                runCatching {
                    val lp = window.attributes
                    lp.preferredDisplayModeId = previousModeId
                    window.attributes = lp
                }
            }
            if (activity != null && previousOrientation != null) activity.requestedOrientation = previousOrientation
        }
    }
}

private tailrec fun Context.findActivity(): Activity? = when (this) {
    is Activity -> this
    is ContextWrapper -> baseContext.findActivity()
    else -> null
}

@Composable
private fun GuestSurface(
    onSurfaceReady: (android.view.Surface) -> Unit,
    onSurfaceDestroyed: () -> Unit,
    onTouch: (action: Int, actionIndex: Int, points: List<TouchPoint>) -> Unit,
    onThreeFingerTouch: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val currentReady by rememberUpdatedState(onSurfaceReady)
    val currentDestroyed by rememberUpdatedState(onSurfaceDestroyed)
    val currentTouch by rememberUpdatedState(onTouch)
    val currentThree by rememberUpdatedState(onThreeFingerTouch)

    AndroidView(
        factory = { context ->
            SurfaceView(context).apply {
                holder.addCallback(object : SurfaceHolder.Callback {
                    override fun surfaceCreated(holder: SurfaceHolder) {
                        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                            runCatching {
                                holder.surface.setFrameRate(
                                    120f,
                                    Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                                )
                            }
                        }
                        currentReady(holder.surface)
                    }

                    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                            runCatching {
                                holder.surface.setFrameRate(
                                    120f,
                                    Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                                )
                            }
                        }
                    }

                    override fun surfaceDestroyed(holder: SurfaceHolder) = currentDestroyed()
                })
                var swallowed = false
                setOnTouchListener { v, event ->
                    val action = event.actionMasked
                    if (action == MotionEvent.ACTION_DOWN) swallowed = false
                    if (!swallowed && action == MotionEvent.ACTION_POINTER_DOWN && event.pointerCount >= 3) {
                        swallowed = true
                        currentTouch(GuestProtocol.ACTION_CANCEL, 0, event.toPoints(v.width, v.height))
                        currentThree()
                    } else if (!swallowed && v.width > 0 && v.height > 0) {
                        currentTouch(action, event.actionIndex, event.toPoints(v.width, v.height))
                    }
                    true
                }
            }
        },
        modifier = modifier,
    )
}

private fun MotionEvent.toPoints(width: Int, height: Int): List<TouchPoint> {
    val w = width.coerceAtLeast(1).toFloat()
    val h = height.coerceAtLeast(1).toFloat()
    return List(pointerCount) { i -> TouchPoint(getPointerId(i), getX(i) / w, getY(i) / h) }
}

@Composable
private fun AndroidThreeButtonNavBar(
    onBack: () -> Unit,
    onHome: () -> Unit,
    onRecents: () -> Unit,
    onMore: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Row(
        modifier = modifier
            .fillMaxWidth()
            .background(Color(0xFF0A0A0A))
            .navigationBarsPadding()
            .height(48.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        IconButton(onClick = onBack, modifier = Modifier.weight(1f)) {
            Icon(
                Icons.AutoMirrored.Filled.ArrowBack,
                contentDescription = stringResource(R.string.action_back),
                tint = Color.White.copy(alpha = 0.9f),
                modifier = Modifier.size(22.dp),
            )
        }
        IconButton(onClick = onHome, modifier = Modifier.weight(1f)) {
            Icon(
                Icons.Filled.Home,
                contentDescription = stringResource(R.string.display_home),
                tint = Color.White.copy(alpha = 0.9f),
                modifier = Modifier.size(22.dp),
            )
        }
        IconButton(onClick = onRecents, modifier = Modifier.weight(1f)) {
            Icon(
                Icons.Filled.Square,
                contentDescription = stringResource(R.string.display_recents),
                tint = Color.White.copy(alpha = 0.9f),
                modifier = Modifier.size(18.dp),
            )
        }
        IconButton(onClick = onMore, modifier = Modifier.size(44.dp)) {
            Icon(
                Icons.Filled.MoreHoriz,
                contentDescription = stringResource(R.string.action_more),
                tint = Color.White.copy(alpha = 0.7f),
                modifier = Modifier.size(20.dp),
            )
        }
    }
}

@Composable
private fun GuestControls(
    onBack: () -> Unit,
    onHome: () -> Unit,
    onRecents: () -> Unit,
    onExit: () -> Unit,
    onStop: () -> Unit,
    locked: Boolean = false,
    onToggleLock: () -> Unit = {},
    modifier: Modifier = Modifier,
) {
    Row(
        modifier = modifier
            .background(Color.Black.copy(alpha = 0.65f), CircleShape)
            .padding(horizontal = 12.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        ControlButton(onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.action_back)) }
        Spacer(Modifier.width(8.dp))
        ControlButton(onHome) { Icon(Icons.Filled.Home, contentDescription = stringResource(R.string.display_home)) }
        Spacer(Modifier.width(8.dp))
        ControlButton(onRecents) { Icon(Icons.Filled.Square, contentDescription = stringResource(R.string.display_recents)) }
        Spacer(Modifier.width(8.dp))
        ControlButton(onToggleLock, active = locked) {
            Icon(
                if (locked) Icons.Filled.Lock else Icons.Filled.LockOpen,
                contentDescription = if (locked) "Unlock controls" else "Pin controls",
            )
        }
        Spacer(Modifier.width(8.dp))
        ControlButton(onExit) { Icon(Icons.Filled.Close, contentDescription = stringResource(R.string.display_leave)) }
        Spacer(Modifier.width(8.dp))
        ControlButton(onStop) { Icon(Icons.Filled.PowerSettingsNew, contentDescription = stringResource(R.string.display_stop)) }
    }
}

@Composable
private fun ControlButton(onClick: () -> Unit, active: Boolean = false, content: @Composable () -> Unit) {
    FloatingActionButton(
        onClick = onClick,
        modifier = Modifier.size(42.dp),
        containerColor = if (active) Color(0xFF9BE564).copy(alpha = 0.35f) else Color.White.copy(alpha = 0.15f),
        contentColor = if (active) Color(0xFF9BE564) else Color.White,
        content = content,
    )
}
