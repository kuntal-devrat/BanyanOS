package com.hexadecinull.vineos.ui.screens

import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.os.Build
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Animation
import androidx.compose.material.icons.filled.Brightness6
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.ColorLens
import androidx.compose.material.icons.filled.DarkMode
import androidx.compose.material.icons.filled.LightMode
import androidx.compose.material.icons.filled.Palette
import androidx.compose.material.icons.filled.ScreenLockPortrait
import androidx.compose.material.icons.filled.Vibration
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AccentColor
import com.hexadecinull.vineos.data.models.AnimationLevel
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.ThemeMode
import com.hexadecinull.vineos.ui.components.BoxAnimatedVisibility
import com.hexadecinull.vineos.ui.components.IconBadge
import com.hexadecinull.vineos.ui.components.RowTexts
import com.hexadecinull.vineos.ui.components.SectionLabel
import com.hexadecinull.vineos.ui.components.SettingsChoiceRow
import com.hexadecinull.vineos.ui.components.SettingsDivider
import com.hexadecinull.vineos.ui.components.SettingsGroup
import com.hexadecinull.vineos.ui.components.SettingsSwitchRow
import com.hexadecinull.vineos.ui.components.StatPill
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.theme.VineColors
import com.hexadecinull.vineos.ui.theme.rememberMotion
import com.hexadecinull.vineos.util.LocaleHelper

typealias SettingsUpdate = ((AppSettings) -> AppSettings) -> Unit

fun Context.findAppActivity(): Activity? {
    var c: Context? = this
    while (c is ContextWrapper) {
        if (c is Activity) return c
        c = c.baseContext
    }
    return null
}

/** Theme, accent, AMOLED black, dynamic colour and animations. */
@Composable
fun AppearanceSettingsScreen(settings: AppSettings, update: SettingsUpdate, onBack: () -> Unit, modifier: Modifier = Modifier) {
    var sheet by remember { mutableStateOf(false) }
    val effectiveDark = settings.themeMode.isDark(isSystemInDarkTheme())
    val dynamicSupported = Build.VERSION.SDK_INT >= Build.VERSION_CODES.S

    VineScaffold(title = stringResource(R.string.settings_appearance), onBack = onBack, modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
        ) {
            ThemePreview(Modifier.padding(horizontal = 16.dp, vertical = 4.dp))

            SectionLabel(stringResource(R.string.appearance_section_theme))
            SettingsGroup {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clickable { sheet = true }
                        .padding(horizontal = 20.dp, vertical = 14.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(16.dp),
                ) {
                    IconBadge(if (effectiveDark) Icons.Filled.DarkMode else Icons.Filled.LightMode)
                    RowTexts(
                        title = stringResource(R.string.dark_mode),
                        subtitle = darkSummary(settings, effectiveDark),
                        modifier = Modifier.weight(1f),
                    )
                    Switch(
                        checked = effectiveDark,
                        onCheckedChange = { on -> update { it.copy(themeMode = if (on) ThemeMode.DARK else ThemeMode.LIGHT) } },
                    )
                }
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.Brightness6,
                    title = stringResource(R.string.amoled_mode),
                    subtitle = stringResource(R.string.amoled_mode_desc),
                    checked = settings.amoled,
                    onCheckedChange = { v -> update { it.copy(amoled = v) } },
                    enabled = effectiveDark,
                )
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.Palette,
                    title = stringResource(R.string.dynamic_color),
                    subtitle = if (dynamicSupported) {
                        stringResource(R.string.dynamic_color_desc)
                    } else {
                        stringResource(R.string.dynamic_color_unsupported)
                    },
                    checked = settings.dynamicColor && dynamicSupported,
                    onCheckedChange = { v -> update { it.copy(dynamicColor = v) } },
                    enabled = dynamicSupported,
                )
            }

            SectionLabel(stringResource(R.string.appearance_section_accent))
            SettingsGroup {
                AccentPicker(
                    selected = settings.accent,
                    dimmed = settings.dynamicColor && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S,
                    onSelect = { a -> update { it.copy(accent = a, dynamicColor = false) } },
                )
            }

            SectionLabel(stringResource(R.string.appearance_section_motion))
            SettingsGroup {
                SettingsChoiceRow(
                    icon = Icons.Filled.Animation,
                    title = stringResource(R.string.animations),
                    options = AnimationLevel.entries,
                    selected = settings.animations,
                    label = { stringResource(it.labelRes) },
                    description = { stringResource(it.descRes) },
                    onSelected = { v -> update { it.copy(animations = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.Vibration,
                    title = stringResource(R.string.haptics),
                    subtitle = stringResource(R.string.haptics_desc),
                    checked = settings.haptics,
                    onCheckedChange = { v -> update { it.copy(haptics = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    icon = Icons.Filled.ScreenLockPortrait,
                    title = stringResource(R.string.keep_screen_on),
                    subtitle = stringResource(R.string.keep_screen_on_desc),
                    checked = settings.keepScreenOn,
                    onCheckedChange = { v -> update { it.copy(keepScreenOn = v) } },
                )
            }
        }
    }

    if (sheet) DarkModeSheet(settings, effectiveDark, update) { sheet = false }
}

@Composable
private fun darkSummary(settings: AppSettings, effectiveDark: Boolean): String {
    val mode = stringResource(settings.themeMode.labelRes)
    return if (effectiveDark && settings.amoled) stringResource(R.string.dark_summary_amoled, mode) else mode
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun DarkModeSheet(settings: AppSettings, effectiveDark: Boolean, update: SettingsUpdate, onDismiss: () -> Unit) {
    ModalBottomSheet(onDismissRequest = onDismiss) {
        Column(modifier = Modifier.padding(bottom = 24.dp)) {
            Text(
                stringResource(R.string.dark_mode_options),
                style = MaterialTheme.typography.titleLarge,
                modifier = Modifier.padding(horizontal = 24.dp, vertical = 8.dp),
            )
            ThemeMode.entries.forEach { mode ->
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .selectable(selected = settings.themeMode == mode, role = Role.RadioButton) { update { it.copy(themeMode = mode) } }
                        .padding(horizontal = 24.dp, vertical = 12.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(16.dp),
                ) {
                    RadioButton(selected = settings.themeMode == mode, onClick = null)
                    Text(stringResource(mode.labelRes), style = MaterialTheme.typography.bodyLarge)
                }
            }
            Spacer(Modifier.height(8.dp))
            SettingsSwitchRow(
                icon = Icons.Filled.Brightness6,
                title = stringResource(R.string.amoled_mode),
                subtitle = if (effectiveDark) stringResource(R.string.amoled_mode_desc) else stringResource(R.string.amoled_needs_dark),
                checked = settings.amoled,
                onCheckedChange = { v -> update { it.copy(amoled = v) } },
                enabled = effectiveDark,
            )
        }
    }
}

@Composable
private fun AccentPicker(selected: AccentColor, dimmed: Boolean, onSelect: (AccentColor) -> Unit) {
    val motion = rememberMotion()
    Row(
        modifier = Modifier
            .horizontalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 14.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        AccentColor.entries.forEach { accent ->
            val isSelected = accent == selected && !dimmed
            val ring by animateColorAsState(
                targetValue = if (isSelected) MaterialTheme.colorScheme.onSurface else Color.Transparent,
                animationSpec = motion.tweenSpec(220),
                label = "accentRing",
            )
            Column(
                horizontalAlignment = Alignment.CenterHorizontally,
                modifier = Modifier
                    .clip(RoundedCornerShape(16.dp))
                    .clickable { onSelect(accent) }
                    .padding(8.dp),
            ) {
                Box(
                    modifier = Modifier
                        .size(58.dp)
                        .border(3.dp, ring, CircleShape)
                        .padding(6.dp)
                        .clip(CircleShape)
                        .background(VineColors.preview(accent)),
                    contentAlignment = Alignment.Center,
                ) {
                    BoxAnimatedVisibility(
                        visible = isSelected,
                        enter = scaleIn(motion.springSpec()) + fadeIn(motion.tweenSpec(150)),
                        exit = scaleOut(motion.tweenSpec(120)) + fadeOut(motion.tweenSpec(120)),
                    ) {
                        Icon(Icons.Filled.Check, contentDescription = null, tint = Color.Black.copy(alpha = 0.75f))
                    }
                }
                Spacer(Modifier.height(6.dp))
                Text(
                    stringResource(accent.labelRes),
                    style = MaterialTheme.typography.labelMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }
}

@Composable
private fun ThemePreview(modifier: Modifier = Modifier) {
    Surface(modifier = modifier.fillMaxWidth(), shape = RoundedCornerShape(28.dp), color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Surface(shape = RoundedCornerShape(20.dp), color = MaterialTheme.colorScheme.surfaceContainerHigh) {
                Row(
                    Modifier.padding(16.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(14.dp),
                ) {
                    Surface(
                        shape = RoundedCornerShape(14.dp),
                        color = MaterialTheme.colorScheme.secondaryContainer,
                        modifier = Modifier.size(48.dp),
                    ) {
                        Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                            Icon(Icons.Filled.ColorLens, contentDescription = null, tint = MaterialTheme.colorScheme.onSecondaryContainer)
                        }
                    }
                    Column(Modifier.weight(1f)) {
                        Text(
                            stringResource(R.string.preview_title),
                            style = MaterialTheme.typography.titleMedium,
                            color = MaterialTheme.colorScheme.onSurface,
                        )
                        Text(
                            stringResource(R.string.preview_subtitle),
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                        Spacer(Modifier.height(6.dp))
                        Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                            StatPill("arm64-v8a")
                            StatPill(
                                "684 MB",
                                container = MaterialTheme.colorScheme.surfaceVariant,
                                content = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                    }
                }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.fillMaxWidth()) {
                PreviewPill(
                    stringResource(R.string.preview_primary),
                    MaterialTheme.colorScheme.primary,
                    MaterialTheme.colorScheme.onPrimary,
                    Modifier.weight(1f),
                )
                PreviewPill(
                    stringResource(R.string.preview_tonal),
                    MaterialTheme.colorScheme.secondaryContainer,
                    MaterialTheme.colorScheme.onSecondaryContainer,
                    Modifier.weight(1f),
                )
                PreviewPill(
                    stringResource(R.string.preview_accent),
                    MaterialTheme.colorScheme.tertiaryContainer,
                    MaterialTheme.colorScheme.onTertiaryContainer,
                    Modifier.weight(1f),
                )
            }
        }
    }
}

@Composable
private fun PreviewPill(text: String, container: Color, content: Color, modifier: Modifier) {
    Surface(modifier = modifier, shape = RoundedCornerShape(50), color = container) {
        Box(Modifier.padding(vertical = 10.dp), contentAlignment = Alignment.Center) {
            Text(text, style = MaterialTheme.typography.labelLarge, color = content, maxLines = 1)
        }
    }
}

/** The app language. */
@Composable
fun LanguageSettingsScreen(settings: AppSettings, update: SettingsUpdate, onBack: () -> Unit, modifier: Modifier = Modifier) {
    val context = LocalContext.current
    val options = listOf(AppSettings.LANGUAGE_SYSTEM) + AppSettings.LANGUAGES
    VineScaffold(title = stringResource(R.string.settings_language), onBack = onBack, modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
        ) {
            Text(
                stringResource(R.string.language_hint),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 24.dp, vertical = 8.dp),
            )
            SettingsGroup {
                options.forEachIndexed { index, tag ->
                    val selected = settings.language == tag
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .selectable(selected = selected, role = Role.RadioButton) {
                                if (!selected) {
                                    LocaleHelper.write(context, tag)
                                    update { it.copy(language = tag) }
                                    context.findAppActivity()?.recreate()
                                }
                            }
                            .padding(horizontal = 20.dp, vertical = 16.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(16.dp),
                    ) {
                        RadioButton(selected = selected, onClick = null)
                        Column(Modifier.weight(1f)) {
                            Text(
                                if (tag == AppSettings.LANGUAGE_SYSTEM) {
                                    stringResource(R.string.language_system)
                                } else {
                                    LocaleHelper.displayName(tag)
                                },
                                style = MaterialTheme.typography.titleMedium,
                            )
                            if (tag == AppSettings.LANGUAGE_SYSTEM) {
                                Text(
                                    stringResource(R.string.language_system_desc),
                                    style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                            }
                        }
                    }
                    if (index < options.lastIndex) SettingsDivider()
                }
            }
        }
    }
}
