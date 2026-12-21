package com.hexadecinull.vineos.ui.components

import android.os.Build
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.OpenInNew
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Stop
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.IconButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.data.models.VMStatus
import com.hexadecinull.vineos.ui.theme.color
import com.hexadecinull.vineos.ui.theme.labelRes
import com.hexadecinull.vineos.ui.theme.pressScale
import com.hexadecinull.vineos.ui.theme.rememberMotion

/** One instance on the home screen: name, status, resources and the start, stop and open buttons. */
@Composable
fun InstanceCard(
    instance: VMInstance,
    onLaunchClick: (VMInstance) -> Unit,
    onStopClick: (VMInstance) -> Unit,
    onCardClick: (VMInstance) -> Unit,
    onDeleteClick: (VMInstance) -> Unit,
    onSettingsClick: (VMInstance) -> Unit,
    modifier: Modifier = Modifier,
    onOpenClick: (VMInstance) -> Unit = onLaunchClick,
    technicalInfo: Boolean = false,
) {
    var showMenu by remember { mutableStateOf(false) }
    val motion = rememberMotion()
    val interaction = remember { MutableInteractionSource() }
    val statusColor by animateColorAsState(instance.status.color(), motion.tweenSpec(300), label = "statusColor")
    val isActive = instance.status == VMStatus.RUNNING || instance.status == VMStatus.BOOTING

    Surface(
        onClick = { if (isActive) onOpenClick(instance) else onCardClick(instance) },
        interactionSource = interaction,
        modifier = modifier
            .fillMaxWidth()
            .pressScale(interaction),
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surfaceContainer,
    ) {
        Column {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(16.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(14.dp),
            ) {
                Box(contentAlignment = Alignment.BottomEnd) {
                    Box(
                        modifier = Modifier
                            .size(54.dp)
                            .clip(RoundedCornerShape(16.dp))
                            .background(MaterialTheme.colorScheme.secondaryContainer),
                        contentAlignment = Alignment.Center,
                    ) { Text(text = instance.iconEmoji, fontSize = 26.sp) }
                    StatusDot(instance.status, statusColor)
                }

                Column(modifier = Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                    Text(
                        text = instance.name,
                        style = MaterialTheme.typography.titleMedium,
                        color = MaterialTheme.colorScheme.onSurface,
                        maxLines = 1,
                    )
                    Text(
                        text = instance.androidVersionDisplay,
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        maxLines = 1,
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                        AnimatedContent(
                            targetState = instance.status,
                            transitionSpec = {
                                val enter = fadeIn(motion.tweenSpec(220)) + scaleIn(motion.tweenSpec(220), 0.85f)
                                enter togetherWith fadeOut(motion.tweenSpec(120))
                            },
                            label = "statusChip",
                        ) { status -> StatusChip(stringResource(status.labelRes()), status.color()) }
                        if (instance.isRooted) SuChip()
                    }
                }

                Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    AnimatedContent(
                        targetState = instance.status,
                        transitionSpec = {
                            val enter = fadeIn(motion.tweenSpec(200)) + scaleIn(motion.springSpec(), 0.6f)
                            val exit = fadeOut(motion.tweenSpec(100)) + scaleOut(motion.tweenSpec(100), 0.6f)
                            enter togetherWith exit
                        },
                        label = "actionButton",
                    ) { status ->
                        when (status) {
                            VMStatus.STOPPED, VMStatus.ERROR -> FilledIconButton(
                                onClick = { onLaunchClick(instance) },
                                modifier = Modifier.size(42.dp),
                                colors = IconButtonDefaults.filledIconButtonColors(
                                    containerColor = MaterialTheme.colorScheme.primaryContainer,
                                ),
                            ) {
                                Icon(
                                    Icons.Filled.PlayArrow,
                                    contentDescription = stringResource(R.string.card_start, instance.name),
                                    tint = MaterialTheme.colorScheme.onPrimaryContainer,
                                    modifier = Modifier.size(22.dp),
                                )
                            }
                            VMStatus.RUNNING, VMStatus.BOOTING -> Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                FilledIconButton(
                                    onClick = { onOpenClick(instance) },
                                    modifier = Modifier.size(42.dp),
                                    colors = IconButtonDefaults.filledIconButtonColors(
                                        containerColor = MaterialTheme.colorScheme.primaryContainer,
                                    ),
                                ) {
                                    Icon(
                                        Icons.AutoMirrored.Filled.OpenInNew,
                                        contentDescription = stringResource(R.string.action_open),
                                        tint = MaterialTheme.colorScheme.onPrimaryContainer,
                                        modifier = Modifier.size(20.dp),
                                    )
                                }
                                FilledIconButton(
                                    onClick = { onStopClick(instance) },
                                    modifier = Modifier.size(42.dp),
                                    colors = IconButtonDefaults.filledIconButtonColors(
                                        containerColor = MaterialTheme.colorScheme.errorContainer,
                                    ),
                                ) {
                                    Icon(
                                        Icons.Filled.Stop,
                                        contentDescription = stringResource(R.string.card_stop, instance.name),
                                        tint = MaterialTheme.colorScheme.onErrorContainer,
                                        modifier = Modifier.size(22.dp),
                                    )
                                }
                            }
                            else -> Spacer(Modifier.size(42.dp))
                        }
                    }
                    Box {
                        IconButton(onClick = { showMenu = true }, modifier = Modifier.size(40.dp)) {
                            Icon(
                                Icons.Filled.MoreVert,
                                contentDescription = stringResource(R.string.action_more),
                                modifier = Modifier.size(20.dp),
                                tint = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                        DropdownMenu(expanded = showMenu, onDismissRequest = { showMenu = false }) {
                            DropdownMenuItem(
                                text = { Text(stringResource(R.string.card_view_details)) },
                                onClick = {
                                    showMenu = false
                                    onCardClick(instance)
                                },
                            )
                            DropdownMenuItem(
                                text = { Text(stringResource(R.string.instance_settings_title)) },
                                onClick = {
                                    showMenu = false
                                    onSettingsClick(instance)
                                },
                            )
                            DropdownMenuItem(
                                text = { Text(stringResource(R.string.action_delete), color = MaterialTheme.colorScheme.error) },
                                onClick = {
                                    showMenu = false
                                    onDeleteClick(instance)
                                },
                                enabled = instance.status == VMStatus.STOPPED,
                            )
                        }
                    }
                }
            }
            if (technicalInfo) {
                val kernel = System.getProperty("os.version")?.substringBefore('-')
                val abi = Build.SUPPORTED_ABIS.firstOrNull().orEmpty()
                Text(
                    text = "kernel $kernel | $abi | ${instance.ramMb} MB | ns mnt pid uts ipc net",
                    style = MaterialTheme.typography.labelSmall,
                    fontFamily = FontFamily.Monospace,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(start = 16.dp, end = 16.dp, bottom = 12.dp),
                )
            }
        }
    }
}

@Composable
private fun StatusDot(status: VMStatus, color: Color) {
    val transition = rememberInfiniteTransition(label = "dotPulse")
    val pulse by transition.animateFloat(
        initialValue = 1f,
        targetValue = 0.35f,
        animationSpec = infiniteRepeatable(tween(750), RepeatMode.Reverse),
        label = "dotAlpha",
    )
    val motion = rememberMotion()
    val alpha = if (status == VMStatus.BOOTING && motion.enabled) pulse else 1f
    Box(
        modifier = Modifier
            .size(16.dp)
            .clip(CircleShape)
            .background(MaterialTheme.colorScheme.surfaceContainer)
            .padding(2.5.dp),
    ) {
        Box(
            modifier = Modifier
                .fillMaxSize()
                .alpha(alpha)
                .clip(CircleShape)
                .background(color),
        )
    }
}

@Composable
private fun StatusChip(text: String, color: Color) {
    Surface(color = color.copy(alpha = 0.16f), shape = RoundedCornerShape(8.dp)) {
        Text(
            text = text,
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 2.dp),
            style = MaterialTheme.typography.labelMedium,
            color = color,
            fontWeight = FontWeight.SemiBold,
            maxLines = 1,
            softWrap = false,
        )
    }
}

@Composable
private fun SuChip() {
    Surface(color = MaterialTheme.colorScheme.tertiaryContainer, shape = RoundedCornerShape(8.dp)) {
        Text(
            text = "SU",
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 2.dp),
            style = MaterialTheme.typography.labelMedium,
            color = MaterialTheme.colorScheme.onTertiaryContainer,
            fontWeight = FontWeight.Bold,
            fontFamily = FontFamily.Monospace,
        )
    }
}
