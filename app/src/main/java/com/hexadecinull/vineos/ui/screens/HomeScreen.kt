package com.hexadecinull.vineos.ui.screens

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.outlined.PhoneAndroid
import androidx.compose.material3.Button
import androidx.compose.material3.ExtendedFloatingActionButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.scale
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.ui.components.InstanceCard
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.theme.rememberMotion
import com.hexadecinull.vineos.ui.theme.staggeredEntrance

/** The instance list. */
@Composable
fun HomeScreen(
    instances: List<VMInstance>,
    onLaunchInstance: (VMInstance) -> Unit,
    onStopInstance: (VMInstance) -> Unit,
    onInstanceDetail: (VMInstance) -> Unit,
    onDeleteInstance: (VMInstance) -> Unit,
    onInstanceSettings: (VMInstance) -> Unit,
    onCreateInstance: () -> Unit,
    onOpenInstance: (VMInstance) -> Unit = onLaunchInstance,
    modifier: Modifier = Modifier,
    technicalInfo: Boolean = false,
) {
    VineScaffold(
        title = stringResource(R.string.nav_instances),
        modifier = modifier,
        floatingActionButton = {
            ExtendedFloatingActionButton(
                onClick = onCreateInstance,
                icon = { Icon(Icons.Filled.Add, contentDescription = null) },
                text = { Text(stringResource(R.string.home_new_instance)) },
            )
        },
    ) { innerPadding ->
        val motion = rememberMotion()
        AnimatedContent(
            targetState = instances.isEmpty(),
            transitionSpec = { fadeIn(motion.tweenSpec(300)) togetherWith fadeOut(motion.tweenSpec(150)) },
            label = "homeContent",
        ) { isEmpty ->
            if (isEmpty) {
                HomeEmptyState(onCreateInstance = onCreateInstance, modifier = Modifier.fillMaxSize().padding(innerPadding))
            } else {
                LazyColumn(
                    modifier = Modifier.fillMaxSize().padding(innerPadding),
                    contentPadding = PaddingValues(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 96.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    itemsIndexed(items = instances, key = { _, item -> item.id }) { index, instance ->
                        InstanceCard(
                            instance = instance,
                            onLaunchClick = onLaunchInstance,
                            onOpenClick = onOpenInstance,
                            onStopClick = onStopInstance,
                            onCardClick = onInstanceDetail,
                            onDeleteClick = onDeleteInstance,
                            onSettingsClick = onInstanceSettings,
                            technicalInfo = technicalInfo,
                            modifier = Modifier
                                .animateItem()
                                .staggeredEntrance(index, maxSteps = 6),
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun HomeEmptyState(onCreateInstance: () -> Unit, modifier: Modifier = Modifier) {
    val transition = rememberInfiniteTransition(label = "emptyFloat")
    val motion = rememberMotion()
    val float by transition.animateFloat(
        initialValue = 0.96f,
        targetValue = 1.04f,
        animationSpec = infiniteRepeatable(tween(2200), RepeatMode.Reverse),
        label = "emptyScale",
    )
    Column(
        modifier = modifier.padding(32.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        Icon(
            imageVector = Icons.Outlined.PhoneAndroid,
            contentDescription = null,
            modifier = Modifier
                .size(88.dp)
                .scale(if (motion.enabled) float else 1f),
            tint = MaterialTheme.colorScheme.primary.copy(alpha = 0.5f),
        )
        Spacer(Modifier.height(20.dp))
        Text(
            text = stringResource(R.string.home_empty_title),
            style = MaterialTheme.typography.headlineSmall,
            color = MaterialTheme.colorScheme.onSurface,
            textAlign = TextAlign.Center,
        )
        Spacer(Modifier.height(8.dp))
        Text(
            text = stringResource(R.string.home_empty_body),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            textAlign = TextAlign.Center,
        )
        Spacer(Modifier.height(28.dp))
        Button(onClick = onCreateInstance) {
            Icon(Icons.Filled.Add, contentDescription = null, modifier = Modifier.size(18.dp))
            Spacer(Modifier.width(8.dp))
            Text(stringResource(R.string.home_create))
        }
    }
}
