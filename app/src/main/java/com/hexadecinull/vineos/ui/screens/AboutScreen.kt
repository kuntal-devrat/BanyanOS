package com.hexadecinull.vineos.ui.screens

import android.content.Context
import android.content.Intent
import android.os.SystemClock
import android.widget.Toast
import androidx.compose.foundation.Image
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.MenuBook
import androidx.compose.material.icons.automirrored.filled.OpenInNew
import androidx.compose.material.icons.filled.BugReport
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.ContentCopy
import androidx.compose.material.icons.filled.Description
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.Gavel
import androidx.compose.material.icons.filled.Group
import androidx.compose.material.icons.filled.History
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.Language
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.filled.PrivacyTip
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.painter.Painter
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.rememberVectorPainter
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.LocalResources
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.core.net.toUri
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.ui.components.SectionLabel
import com.hexadecinull.vineos.ui.components.SettingsDivider
import com.hexadecinull.vineos.ui.components.SettingsGroup
import com.hexadecinull.vineos.ui.components.SettingsNavRow
import com.hexadecinull.vineos.ui.components.SettingsRow
import com.hexadecinull.vineos.ui.components.StatPill
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.theme.VineColors
import com.hexadecinull.vineos.ui.theme.pressScale
import com.hexadecinull.vineos.ui.theme.staggeredEntrance
import com.hexadecinull.vineos.ui.viewmodel.AboutViewModel
import com.hexadecinull.vineos.ui.viewmodel.ProjectCredits
import com.hexadecinull.vineos.ui.viewmodel.ProjectLinks
import com.hexadecinull.vineos.ui.viewmodel.ProjectPeople
import com.hexadecinull.vineos.ui.whatsnew.WhatsNewSheetScaffold
import com.hexadecinull.vineos.util.copyToClipboard

private const val UNLOCK_TAPS = 10
private const val SHOW_FROM_TAP = 3
private const val TAP_WINDOW_MS = 3000L

fun openUrl(context: Context, url: String) {
    runCatching { context.startActivity(Intent(Intent.ACTION_VIEW, url.toUri()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
}

private class TapCounter {
    var taps = 0
    var lastTapMs = 0L
    var toast: Toast? = null
}

@Composable
private fun rememberVersionTap(viewModel: AboutViewModel): () -> Unit {
    val context = LocalContext.current
    val resources = LocalResources.current
    val haptic = LocalHapticFeedback.current
    val enabled by viewModel.developerEnabled.collectAsStateWithLifecycle()
    val haptics by viewModel.haptics.collectAsStateWithLifecycle()
    val counter = remember { TapCounter() }
    return {
        val now = SystemClock.elapsedRealtime()
        if (now - counter.lastTapMs > TAP_WINDOW_MS) counter.taps = 0
        counter.lastTapMs = now
        counter.taps++
        var message: String? = null
        var confirmed = false
        if (counter.taps >= SHOW_FROM_TAP) {
            if (BuildConfig.DEBUG) {
                counter.taps = 0
                message = resources.getString(R.string.about_dev_always)
            } else if (counter.taps >= UNLOCK_TAPS) {
                counter.taps = 0
                confirmed = true
                viewModel.setDeveloper(!enabled)
                message = resources.getString(if (enabled) R.string.about_dev_off else R.string.about_dev_on)
            } else {
                val left = UNLOCK_TAPS - counter.taps
                val tapsLeft = if (enabled) R.string.about_dev_lock_taps else R.string.about_dev_unlock_taps
                message = resources.getString(tapsLeft, left)
            }
        }
        if (haptics) haptic.performHapticFeedback(if (confirmed) HapticFeedbackType.LongPress else HapticFeedbackType.TextHandleMove)
        if (message != null) {
            counter.toast?.cancel()
            counter.toast = Toast.makeText(context, message, Toast.LENGTH_SHORT).also { it.show() }
        }
    }
}

@Composable
private fun LinkRow(icon: ImageVector, title: String, subtitle: String?, url: String) {
    val context = LocalContext.current
    SettingsRow(icon = icon, title = title, subtitle = subtitle, onClick = { openUrl(context, url) }) {
        Icon(Icons.AutoMirrored.Filled.OpenInNew, contentDescription = null, tint = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/** The About page: version, links, contributors and credits, with the release notes sheet docked at the bottom. */
@Composable
fun AboutScreen(
    onBack: () -> Unit,
    onMore: () -> Unit,
    onLicenses: () -> Unit,
    onAgreement: () -> Unit,
    onPrivacy: () -> Unit,
    modifier: Modifier = Modifier,
    viewModel: AboutViewModel = hiltViewModel(),
) {
    val context = LocalContext.current
    val onVersionTap = rememberVersionTap(viewModel)
    VineScaffold(title = stringResource(R.string.about_title), onBack = onBack, modifier = modifier) { padding ->
        WhatsNewSheetScaffold(Modifier.padding(padding).fillMaxSize()) { sheetPadding ->
            Column(
                modifier = Modifier
                    .padding(sheetPadding)
                    .verticalScroll(rememberScrollState())
                    .padding(bottom = 24.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Hero(onVersionTap, Modifier.staggeredEntrance(0))

                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 16.dp, vertical = 8.dp)
                        .staggeredEntrance(1),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    LinkTile(
                        rememberVectorPainter(Icons.Filled.Language),
                        stringResource(R.string.about_link_website),
                        Modifier.weight(1f),
                    ) { openUrl(context, ProjectLinks.WEBSITE) }
                    LinkTile(
                        rememberVectorPainter(Icons.Filled.Code),
                        stringResource(R.string.about_link_source),
                        Modifier.weight(1f),
                    ) { openUrl(context, ProjectLinks.SOURCE) }
                    LinkTile(
                        rememberVectorPainter(Icons.AutoMirrored.Filled.MenuBook),
                        stringResource(R.string.about_link_docs),
                        Modifier.weight(1f),
                    ) { openUrl(context, ProjectLinks.DOCS) }
                    LinkTile(
                        painterResource(R.drawable.ic_discord),
                        stringResource(R.string.about_link_discord),
                        Modifier.weight(1f),
                        tint = Color.Unspecified,
                    ) { openUrl(context, ProjectLinks.DISCORD) }
                }

                Column(Modifier.fillMaxWidth().staggeredEntrance(2)) {
                    SectionLabel(stringResource(R.string.about_developer))
                    SettingsGroup {
                        LinkRow(
                            Icons.Filled.Person,
                            ProjectPeople.DEVELOPER_NAME,
                            stringResource(R.string.about_developer_desc),
                            ProjectLinks.DEVELOPER,
                        )
                        SettingsDivider()
                        LinkRow(
                            Icons.Filled.BugReport,
                            stringResource(R.string.about_report_issue),
                            stringResource(R.string.about_report_issue_desc),
                            ProjectLinks.ISSUES,
                        )
                        SettingsDivider()
                        LinkRow(
                            Icons.Filled.History,
                            stringResource(R.string.about_changelog),
                            stringResource(R.string.about_changelog_desc),
                            ProjectLinks.CHANGELOG,
                        )
                    }
                }

                Column(Modifier.fillMaxWidth().staggeredEntrance(3)) {
                    SectionLabel(stringResource(R.string.about_contributors))
                    SettingsGroup {
                        ProjectPeople.contributors.forEach { person ->
                            SettingsRow(
                                icon = Icons.Filled.Group,
                                title = person.name,
                                subtitle = stringResource(person.roleRes),
                                onClick = person.url?.let { url -> { openUrl(context, url) } },
                            )
                            SettingsDivider()
                        }
                        LinkRow(
                            Icons.Filled.Group,
                            stringResource(R.string.about_all_contributors),
                            stringResource(R.string.about_all_contributors_desc),
                            ProjectLinks.CONTRIBUTORS,
                        )
                    }
                }

                Column(Modifier.fillMaxWidth().staggeredEntrance(4)) {
                    SectionLabel(stringResource(R.string.about_credits))
                    SettingsGroup {
                        ProjectCredits.list.forEachIndexed { index, credit ->
                            LinkRow(Icons.Filled.Favorite, credit.name, stringResource(credit.noteRes), credit.url)
                            if (index < ProjectCredits.list.lastIndex) SettingsDivider()
                        }
                    }
                }

                Column(Modifier.fillMaxWidth().staggeredEntrance(5)) {
                    SectionLabel(stringResource(R.string.about_legal))
                    SettingsGroup {
                        SettingsNavRow(Icons.Filled.Gavel, stringResource(R.string.legal_agreement), null, onAgreement)
                        SettingsDivider()
                        SettingsNavRow(Icons.Filled.PrivacyTip, stringResource(R.string.legal_privacy), null, onPrivacy)
                        SettingsDivider()
                        SettingsNavRow(
                            Icons.Filled.Description,
                            stringResource(R.string.settings_licenses),
                            stringResource(R.string.settings_licenses_desc),
                            onLicenses,
                        )
                        SettingsDivider()
                        LinkRow(
                            Icons.Filled.Gavel,
                            stringResource(R.string.about_license_title),
                            stringResource(R.string.about_license_desc),
                            ProjectLinks.LICENSE,
                        )
                    }
                }

                Column(Modifier.fillMaxWidth().staggeredEntrance(6)) {
                    Spacer(Modifier.height(12.dp))
                    SettingsGroup {
                        SettingsNavRow(
                            Icons.Filled.Info,
                            stringResource(R.string.about_more),
                            stringResource(R.string.about_more_desc),
                            onMore,
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun Hero(onVersionTap: () -> Unit, modifier: Modifier = Modifier) {
    Column(
        modifier = modifier
            .fillMaxWidth()
            .padding(vertical = 16.dp, horizontal = 24.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Surface(shape = RoundedCornerShape(40.dp), color = VineColors.Brand, modifier = Modifier.size(120.dp)) {
            Image(
                painter = painterResource(R.mipmap.ic_launcher_foreground),
                contentDescription = stringResource(R.string.app_name),
                modifier = Modifier.fillMaxSize(),
            )
        }
        Text(
            stringResource(R.string.app_name),
            style = MaterialTheme.typography.displaySmall,
            color = MaterialTheme.colorScheme.onBackground,
        )
        Text(
            stringResource(R.string.about_tagline),
            style = MaterialTheme.typography.bodyLarge,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            textAlign = TextAlign.Center,
        )
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            StatPill(
                BuildConfig.VERSION_NAME,
                modifier = Modifier.clip(RoundedCornerShape(8.dp)).clickable(onClick = onVersionTap),
                container = MaterialTheme.colorScheme.primaryContainer,
                content = MaterialTheme.colorScheme.onPrimaryContainer,
            )
            StatPill(
                "Experimental",
                container = MaterialTheme.colorScheme.errorContainer,
                content = MaterialTheme.colorScheme.onErrorContainer,
            )
            StatPill(
                "GPL-3.0",
                container = MaterialTheme.colorScheme.tertiaryContainer,
                content = MaterialTheme.colorScheme.onTertiaryContainer,
            )
        }
    }
}

@Composable
private fun LinkTile(
    icon: Painter,
    label: String,
    modifier: Modifier = Modifier,
    tint: Color = MaterialTheme.colorScheme.primary,
    onClick: () -> Unit,
) {
    val interaction = remember { androidx.compose.foundation.interaction.MutableInteractionSource() }
    Surface(
        onClick = onClick,
        interactionSource = interaction,
        modifier = modifier.pressScale(interaction),
        shape = RoundedCornerShape(20.dp),
        color = MaterialTheme.colorScheme.surfaceContainer,
    ) {
        Column(
            Modifier.padding(vertical = 14.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            Icon(icon, contentDescription = null, tint = tint)
            Text(label, style = MaterialTheme.typography.labelMedium, maxLines = 1)
        }
    }
}

/** The "More" page behind About: engine, phone and version facts, and the support actions. */
@Composable
fun AboutMoreScreen(
    onBack: () -> Unit,
    onLicenses: () -> Unit,
    modifier: Modifier = Modifier,
    viewModel: AboutViewModel = hiltViewModel(),
) {
    val context = LocalContext.current
    val sections by viewModel.sections.collectAsStateWithLifecycle()
    val copied = stringResource(R.string.about_report_copied)
    val copyReport = {
        viewModel.deviceReport { text ->
            copyToClipboard(context, "BanyanOS", text)
            Toast.makeText(context, copied, Toast.LENGTH_SHORT).show()
        }
    }
    VineScaffold(
        title = stringResource(R.string.about_more),
        onBack = onBack,
        modifier = modifier,
        actions = {
            IconButton(onClick = viewModel::refresh) {
                Icon(Icons.Filled.Refresh, contentDescription = stringResource(R.string.action_refresh))
            }
            IconButton(onClick = copyReport) {
                Icon(Icons.Filled.ContentCopy, contentDescription = stringResource(R.string.about_copy_report))
            }
        },
    ) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 24.dp),
        ) {
            sections.forEachIndexed { index, section ->
                Column(Modifier.staggeredEntrance(index)) {
                    SectionLabel(section.title)
                    SettingsGroup {
                        SelectionContainer {
                            Column(Modifier.padding(vertical = 8.dp)) {
                                section.items.forEach { item ->
                                    Row(
                                        modifier = Modifier
                                            .fillMaxWidth()
                                            .padding(horizontal = 20.dp, vertical = 8.dp),
                                        horizontalArrangement = Arrangement.SpaceBetween,
                                    ) {
                                        Text(
                                            item.label,
                                            style = MaterialTheme.typography.bodyMedium,
                                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                                            modifier = Modifier.weight(0.4f),
                                        )
                                        Text(
                                            item.value,
                                            style = MaterialTheme.typography.bodyMedium,
                                            fontFamily = FontFamily.Monospace,
                                            modifier = Modifier.weight(0.6f),
                                            textAlign = TextAlign.End,
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            }

            SectionLabel(stringResource(R.string.about_section_support))
            SettingsGroup(Modifier.staggeredEntrance(sections.size)) {
                SettingsRow(
                    icon = Icons.Filled.ContentCopy,
                    title = stringResource(R.string.about_copy_report),
                    subtitle = stringResource(R.string.about_copy_report_desc),
                    onClick = copyReport,
                )
                SettingsDivider()
                LinkRow(
                    Icons.Filled.BugReport,
                    stringResource(R.string.about_report_issue),
                    stringResource(R.string.about_report_issue_desc),
                    ProjectLinks.ISSUES,
                )
                SettingsDivider()
                LinkRow(Icons.AutoMirrored.Filled.MenuBook, stringResource(R.string.about_link_docs), null, ProjectLinks.DOCS)
                SettingsDivider()
                SettingsNavRow(
                    Icons.Filled.Description,
                    stringResource(R.string.settings_licenses),
                    stringResource(R.string.settings_licenses_desc),
                    onLicenses,
                )
            }
        }
    }
}
