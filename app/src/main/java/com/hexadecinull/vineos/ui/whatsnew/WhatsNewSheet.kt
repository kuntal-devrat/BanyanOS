package com.hexadecinull.vineos.ui.whatsnew

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.KeyboardArrowUp
import androidx.compose.material3.BottomSheetScaffold
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SheetValue
import androidx.compose.material3.Text
import androidx.compose.material3.rememberBottomSheetScaffoldState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.ui.components.MarkdownView
import com.hexadecinull.vineos.ui.components.StatPill
import kotlinx.coroutines.launch

private val PeekHeight = 72.dp

/** Draws [content] with a persistent release notes sheet docked at the bottom, peeking until it is dragged or tapped open. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun WhatsNewSheetScaffold(
    modifier: Modifier = Modifier,
    viewModel: WhatsNewViewModel = hiltViewModel(),
    content: @Composable (PaddingValues) -> Unit,
) {
    val scaffoldState = rememberBottomSheetScaffoldState()
    val sheet = scaffoldState.bottomSheetState
    val scope = rememberCoroutineScope()
    val unseen by viewModel.unseen.collectAsStateWithLifecycle()
    val releases by viewModel.releases.collectAsStateWithLifecycle()
    val expanded = sheet.targetValue == SheetValue.Expanded

    BackHandler(enabled = expanded) { scope.launch { sheet.partialExpand() } }
    LaunchedEffect(sheet.currentValue) {
        if (sheet.currentValue == SheetValue.Expanded) viewModel.markSeen()
    }

    BottomSheetScaffold(
        modifier = modifier,
        scaffoldState = scaffoldState,
        sheetPeekHeight = PeekHeight,
        sheetDragHandle = null,
        sheetShape = RoundedCornerShape(topStart = 28.dp, topEnd = 28.dp),
        sheetContainerColor = MaterialTheme.colorScheme.surfaceContainerHigh,
        containerColor = MaterialTheme.colorScheme.background,
        sheetContent = {
            SheetTab(expanded, unseen) { scope.launch { if (expanded) sheet.partialExpand() else sheet.expand() } }
            Column(
                Modifier
                    .fillMaxWidth()
                    .verticalScroll(rememberScrollState())
                    .padding(horizontal = 20.dp)
                    .navigationBarsPadding()
                    .padding(bottom = 24.dp),
            ) {
                val list = releases
                when {
                    list == null -> Unit
                    list.isEmpty() -> Text(
                        stringResource(R.string.whatsnew_empty),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    else -> list.forEachIndexed { index, release ->
                        ReleaseItem(release, initiallyOpen = index == 0)
                        if (index < list.lastIndex) HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
                    }
                }
            }
        },
        content = content,
    )
}

@Composable
private fun SheetTab(expanded: Boolean, unseen: Boolean, onToggle: () -> Unit) {
    Column(Modifier.fillMaxWidth().clickable(onClick = onToggle)) {
        Box(
            Modifier
                .align(Alignment.CenterHorizontally)
                .padding(top = 10.dp)
                .size(width = 32.dp, height = 4.dp)
                .clip(CircleShape)
                .background(MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = 0.4f)),
        )
        Row(
            Modifier
                .fillMaxWidth()
                .padding(horizontal = 20.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Icon(Icons.Filled.AutoAwesome, contentDescription = null, tint = MaterialTheme.colorScheme.primary)
            Text(
                stringResource(R.string.about_whats_new, BuildConfig.VERSION_NAME),
                style = MaterialTheme.typography.titleMedium,
                modifier = Modifier
                    .weight(1f)
                    .padding(start = 12.dp),
                maxLines = 1,
            )
            if (unseen) {
                StatPill(
                    stringResource(R.string.whatsnew_new),
                    container = MaterialTheme.colorScheme.primary,
                    content = MaterialTheme.colorScheme.onPrimary,
                )
            }
            Icon(
                if (expanded) Icons.Filled.KeyboardArrowDown else Icons.Filled.KeyboardArrowUp,
                contentDescription = stringResource(if (expanded) R.string.whatsnew_collapse else R.string.whatsnew_expand),
                modifier = Modifier.padding(start = 8.dp),
            )
        }
    }
}

@Composable
private fun ReleaseItem(release: ReleaseNotes, initiallyOpen: Boolean) {
    var open by rememberSaveable(release.version) { mutableStateOf(initiallyOpen) }
    Column(Modifier.fillMaxWidth()) {
        Row(
            Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(12.dp))
                .clickable { open = !open }
                .padding(vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(release.version, style = MaterialTheme.typography.titleLarge, modifier = Modifier.weight(1f))
            Icon(
                if (open) Icons.Filled.KeyboardArrowUp else Icons.Filled.KeyboardArrowDown,
                contentDescription = stringResource(if (open) R.string.whatsnew_collapse else R.string.whatsnew_expand),
            )
        }
        AnimatedVisibility(open) {
            MarkdownView(release.body, Modifier.padding(bottom = 12.dp))
        }
    }
}
