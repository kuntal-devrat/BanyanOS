package com.hexadecinull.vineos.ui.onboarding

import android.Manifest
import android.os.Build
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.animateColorAsState
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Bolt
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.Notifications
import androidx.compose.material.icons.filled.Palette
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.contentColorFor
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
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AccentColor
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.ThemeMode
import com.hexadecinull.vineos.ui.components.SettingsSwitchRow
import com.hexadecinull.vineos.ui.screens.SettingsUpdate
import com.hexadecinull.vineos.ui.screens.findAppActivity
import com.hexadecinull.vineos.ui.theme.VineColors
import com.hexadecinull.vineos.ui.theme.rememberMotion
import com.hexadecinull.vineos.util.LocaleHelper
import com.hexadecinull.vineos.util.Permissions

@Composable
private fun PageFrame(title: String, subtitle: String, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 24.dp, vertical = 16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Text(title, style = MaterialTheme.typography.headlineMedium, color = MaterialTheme.colorScheme.onBackground)
        Text(subtitle, style = MaterialTheme.typography.bodyLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Spacer(Modifier.height(4.dp))
        content()
    }
}

@Composable
private fun InfoCard(
    icon: ImageVector,
    title: String,
    body: String,
    modifier: Modifier = Modifier,
    container: Color = MaterialTheme.colorScheme.surfaceContainer,
    actions: @Composable ColumnScope.() -> Unit = {},
) {
    val content = contentColorFor(container)
    Surface(shape = RoundedCornerShape(24.dp), color = container, modifier = modifier.fillMaxWidth()) {
        Row(Modifier.padding(18.dp), verticalAlignment = Alignment.Top, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            Surface(
                shape = RoundedCornerShape(14.dp),
                color = MaterialTheme.colorScheme.secondaryContainer,
                modifier = Modifier.size(46.dp),
            ) {
                Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                    Icon(icon, contentDescription = null, tint = MaterialTheme.colorScheme.onSecondaryContainer)
                }
            }
            Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(title, style = MaterialTheme.typography.titleMedium, color = content)
                Text(body, style = MaterialTheme.typography.bodyMedium, color = content.copy(alpha = 0.85f))
                actions()
            }
        }
    }
}

@Composable
private fun OptionChip(label: String, selected: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val motion = rememberMotion()
    val container by animateColorAsState(
        if (selected) MaterialTheme.colorScheme.primaryContainer else MaterialTheme.colorScheme.surfaceContainer,
        motion.tweenSpec(220),
        label = "chipBg",
    )
    Surface(onClick = onClick, modifier = modifier, shape = RoundedCornerShape(16.dp), color = container) {
        Row(
            Modifier.padding(horizontal = 16.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            if (selected) {
                Icon(
                    Icons.Filled.Check,
                    contentDescription = null,
                    modifier = Modifier.size(18.dp),
                    tint = MaterialTheme.colorScheme.onPrimaryContainer,
                )
            }
            Text(
                label,
                style = MaterialTheme.typography.titleSmall,
                color = if (selected) MaterialTheme.colorScheme.onPrimaryContainer else MaterialTheme.colorScheme.onSurface,
                maxLines = 1,
            )
        }
    }
}

@Composable
fun WelcomePage() {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 24.dp, vertical = 16.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(16.dp),
    ) {
        Spacer(Modifier.height(24.dp))
        Surface(shape = RoundedCornerShape(36.dp), color = VineColors.Brand, modifier = Modifier.size(112.dp)) {
            Image(painter = painterResource(R.mipmap.ic_launcher_foreground), contentDescription = null, modifier = Modifier.fillMaxSize())
        }
        Text(
            stringResource(R.string.onboarding_welcome_title),
            style = MaterialTheme.typography.headlineLarge,
            textAlign = TextAlign.Center,
        )
        Text(
            stringResource(R.string.onboarding_welcome_body),
            style = MaterialTheme.typography.bodyLarge,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            textAlign = TextAlign.Center,
        )
    }
}

@Composable
fun WaysPage() {
    PageFrame(stringResource(R.string.onboarding_what_title), stringResource(R.string.onboarding_what_body)) {
        InfoCard(
            Icons.Filled.Memory,
            stringResource(R.string.onboarding_way_hv_title),
            stringResource(R.string.onboarding_way_hv_body),
        )
        InfoCard(
            Icons.Filled.Bolt,
            stringResource(R.string.onboarding_way_container_title),
            stringResource(R.string.onboarding_way_container_body),
        )
        Text(
            stringResource(R.string.onboarding_what_note),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@Composable
fun StylePage(settings: AppSettings, update: SettingsUpdate) {
    val context = LocalContext.current
    val tags = remember { listOf(AppSettings.LANGUAGE_SYSTEM) + AppSettings.LANGUAGES }
    val names = remember { AppSettings.LANGUAGES.associateWith { LocaleHelper.displayName(it) } }
    val systemLabel = stringResource(R.string.language_system)
    val listState = rememberLazyListState(initialFirstVisibleItemIndex = (tags.indexOf(settings.language) - 1).coerceAtLeast(0))
    val dynamicSupported = Build.VERSION.SDK_INT >= Build.VERSION_CODES.S
    val dynamicOn = settings.dynamicColor && dynamicSupported

    PageFrame(stringResource(R.string.onboarding_theme_title), stringResource(R.string.onboarding_style_body)) {
        Text(stringResource(R.string.onboarding_choose_language), style = MaterialTheme.typography.titleMedium)
        LazyRow(state = listState, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            items(tags) { tag ->
                val selected = settings.language == tag
                OptionChip(if (tag == AppSettings.LANGUAGE_SYSTEM) systemLabel else names[tag].orEmpty(), selected) {
                    if (!selected) {
                        LocaleHelper.write(context, tag)
                        update { it.copy(language = tag) }
                        context.findAppActivity()?.recreate()
                    }
                }
            }
        }
        Text(stringResource(R.string.settings_appearance), style = MaterialTheme.typography.titleMedium)
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            ThemeMode.entries.forEach { mode ->
                OptionChip(stringResource(mode.labelRes), settings.themeMode == mode, Modifier.weight(1f)) {
                    update { it.copy(themeMode = mode) }
                }
            }
        }
        Surface(shape = RoundedCornerShape(24.dp), color = MaterialTheme.colorScheme.surfaceContainer, modifier = Modifier.fillMaxWidth()) {
            SettingsSwitchRow(
                icon = Icons.Filled.Palette,
                title = stringResource(R.string.dynamic_color),
                subtitle = stringResource(if (dynamicSupported) R.string.dynamic_color_desc else R.string.dynamic_color_unsupported),
                checked = dynamicOn,
                onCheckedChange = { on -> update { it.copy(dynamicColor = on) } },
                enabled = dynamicSupported,
            )
        }
        Row(Modifier.fillMaxWidth().alpha(if (dynamicOn) 0.5f else 1f), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            AccentColor.entries.forEach { accent ->
                Box(
                    Modifier
                        .weight(1f)
                        .height(44.dp)
                        .clip(CircleShape)
                        .background(VineColors.preview(accent))
                        .clickable { update { it.copy(accent = accent, dynamicColor = false) } },
                    contentAlignment = Alignment.Center,
                ) {
                    if (settings.accent == accent && !dynamicOn) {
                        Icon(Icons.Filled.Check, contentDescription = null, tint = Color.Black.copy(alpha = 0.75f))
                    }
                }
            }
        }
    }
}

@Composable
fun AgreementPage(accepted: Boolean, onAccepted: (Boolean) -> Unit, onOpenAgreement: () -> Unit, onOpenPrivacy: () -> Unit) {
    PageFrame(stringResource(R.string.onboarding_agreement_title), stringResource(R.string.onboarding_agreement_body)) {
        OutlinedButton(onClick = onOpenAgreement, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.legal_agreement)) }
        OutlinedButton(onClick = onOpenPrivacy, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.legal_privacy)) }
        Row(
            Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(16.dp))
                .clickable { onAccepted(!accepted) }
                .padding(vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Checkbox(checked = accepted, onCheckedChange = null)
            Spacer(Modifier.width(12.dp))
            Text(
                stringResource(R.string.onboarding_agreement_accept),
                style = MaterialTheme.typography.bodyLarge,
                modifier = Modifier.weight(1f),
            )
        }
        Text(
            stringResource(R.string.onboarding_agreement_alpha),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@Composable
fun CheckPage(viewModel: PhoneCheckViewModel = hiltViewModel()) {
    val state by viewModel.state.collectAsStateWithLifecycle()
    PageFrame(stringResource(R.string.onboarding_check_title), stringResource(R.string.onboarding_check_body)) {
        when (val current = state) {
            PhoneCheck.Running -> Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                CircularProgressIndicator(Modifier.size(24.dp), strokeWidth = 3.dp)
                Text(stringResource(R.string.onboarding_check_running), style = MaterialTheme.typography.bodyLarge)
            }
            PhoneCheck.Failed -> {
                Text(
                    stringResource(R.string.onboarding_check_failed_body),
                    style = MaterialTheme.typography.bodyLarge,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                OutlinedButton(onClick = viewModel::check) { Text(stringResource(R.string.onboarding_check_retry)) }
            }
            is PhoneCheck.Done -> {
                val summary = current.summary
                val problem = summary.problem?.takeIf { it.isNotBlank() }
                if (summary.ready) {
                    InfoCard(
                        Icons.Filled.Check,
                        stringResource(R.string.onboarding_check_ready_title),
                        stringResource(R.string.onboarding_check_ready_body, summary.backendLabel),
                        container = MaterialTheme.colorScheme.primaryContainer,
                    )
                } else {
                    InfoCard(
                        Icons.Filled.Info,
                        stringResource(R.string.onboarding_check_blocked_title),
                        listOfNotNull(problem, stringResource(R.string.onboarding_check_blocked_body)).joinToString("\n\n"),
                        container = MaterialTheme.colorScheme.secondaryContainer,
                    )
                }
                FactsCard(
                    listOf(
                        stringResource(R.string.onboarding_check_engine) to summary.backendLabel,
                        stringResource(R.string.onboarding_check_hypervisor) to summary.hypervisor,
                        stringResource(R.string.onboarding_check_chip) to summary.socLabel,
                    ),
                )
            }
        }
        NotificationCard()
    }
}

@Composable
private fun FactsCard(facts: List<Pair<String, String>>) {
    Surface(shape = RoundedCornerShape(24.dp), color = MaterialTheme.colorScheme.surfaceContainer, modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(horizontal = 18.dp, vertical = 8.dp)) {
            facts.filter { it.second.isNotBlank() }.forEach { (label, value) ->
                Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text(
                        label,
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.weight(0.4f),
                    )
                    Text(value, style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(0.6f), textAlign = TextAlign.End)
                }
            }
        }
    }
}

@Composable
private fun NotificationCard() {
    val context = LocalContext.current
    var granted by remember { mutableStateOf(Permissions.notificationsGranted(context)) }
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) {
        granted = Permissions.notificationsGranted(context)
    }
    if (granted) return
    InfoCard(
        Icons.Filled.Notifications,
        stringResource(R.string.perm_notifications),
        stringResource(R.string.perm_notifications_desc),
    ) {
        FilledTonalButton(
            onClick = {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) launcher.launch(Manifest.permission.POST_NOTIFICATIONS)
            },
        ) {
            Text(stringResource(R.string.action_allow))
        }
    }
}
