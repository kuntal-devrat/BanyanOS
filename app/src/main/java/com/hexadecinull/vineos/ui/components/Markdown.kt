package com.hexadecinull.vineos.ui.components

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.LinkAnnotation
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextLinkStyles
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.text.withLink
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp

sealed interface MdBlock {
    data class Heading(val level: Int, val text: String) : MdBlock
    data class Paragraph(val text: String) : MdBlock
    data class Bullet(val text: String) : MdBlock
    data class TableRow(val cells: List<String>, val header: Boolean) : MdBlock
    data object Rule : MdBlock
}

object MarkdownParser {
    fun parse(source: String): List<MdBlock> {
        val blocks = mutableListOf<MdBlock>()
        val paragraph = StringBuilder()
        var tableHeaderPending = false

        fun flush() {
            if (paragraph.isNotBlank()) blocks += MdBlock.Paragraph(paragraph.toString().trim())
            paragraph.clear()
        }

        for (raw in source.lines()) {
            val line = raw.trimEnd()
            val trimmed = line.trim()
            when {
                trimmed.isEmpty() -> {
                    flush()
                    tableHeaderPending = false
                }
                trimmed.startsWith("#") -> {
                    flush()
                    val level = trimmed.takeWhile { it == '#' }.length.coerceIn(1, 6)
                    blocks += MdBlock.Heading(level, trimmed.drop(level).trim())
                }
                trimmed == "---" || trimmed == "***" -> {
                    flush()
                    blocks += MdBlock.Rule
                }
                trimmed.startsWith("|") -> {
                    flush()
                    val cells = trimmed.trim('|').split('|').map { it.trim() }
                    val separator = cells.all { c -> c.isNotEmpty() && c.all { it == '-' || it == ':' } }
                    if (!separator) {
                        blocks += MdBlock.TableRow(cells, header = !tableHeaderPending)
                        tableHeaderPending = true
                    }
                }
                trimmed.startsWith("- ") || trimmed.startsWith("* ") -> {
                    flush()
                    blocks += MdBlock.Bullet(trimmed.drop(2).trim())
                }
                Regex("^\\d+\\.\\s").containsMatchIn(trimmed) -> {
                    flush()
                    blocks += MdBlock.Bullet(trimmed)
                }
                else -> {
                    if (paragraph.isNotEmpty()) paragraph.append(' ')
                    paragraph.append(trimmed)
                }
            }
        }
        flush()
        return blocks
    }
}

private val inlinePattern = Regex("\\*\\*(.+?)\\*\\*|`([^`]+)`|\\[([^\\]]+)]\\(([^)]+)\\)")

@Composable
private fun rememberInline(
    text: String,
    linkColor: androidx.compose.ui.graphics.Color,
    codeBackground: androidx.compose.ui.graphics.Color,
): AnnotatedString = remember(text, linkColor, codeBackground) {
    buildAnnotatedString {
        var cursor = 0
        for (m in inlinePattern.findAll(text)) {
            if (m.range.first > cursor) append(text.substring(cursor, m.range.first))
            when {
                m.groups[1] != null -> withStyle(SpanStyle(fontWeight = FontWeight.Bold)) { append(m.groupValues[1]) }
                m.groups[2] != null -> withStyle(
                    SpanStyle(fontFamily = FontFamily.Monospace, background = codeBackground),
                ) { append(m.groupValues[2]) }
                else -> {
                    val url = m.groupValues[4]
                    if (url.startsWith("http")) {
                        withLink(
                            LinkAnnotation.Url(
                                url,
                                TextLinkStyles(SpanStyle(color = linkColor, textDecoration = TextDecoration.Underline)),
                            ),
                        ) {
                            append(m.groupValues[3])
                        }
                    } else {
                        append(m.groupValues[3])
                    }
                }
            }
            cursor = m.range.last + 1
        }
        if (cursor < text.length) append(text.substring(cursor))
    }
}

/** Draws the small Markdown subset used by the legal texts and release notes. */
@Composable
fun MarkdownView(source: String, modifier: Modifier = Modifier) {
    val blocks = remember(source) { MarkdownParser.parse(source) }
    val scheme = MaterialTheme.colorScheme
    Column(modifier = modifier, verticalArrangement = Arrangement.spacedBy(10.dp)) {
        blocks.forEach { block ->
            when (block) {
                is MdBlock.Heading -> {
                    val style = when (block.level) {
                        1 -> MaterialTheme.typography.headlineMedium
                        2 -> MaterialTheme.typography.titleLarge
                        else -> MaterialTheme.typography.titleMedium
                    }
                    Text(
                        rememberInline(block.text, scheme.primary, scheme.surfaceContainerHigh),
                        style = style,
                        color = if (block.level <= 2) scheme.onBackground else scheme.primary,
                        modifier = Modifier.padding(top = if (block.level <= 2) 10.dp else 4.dp),
                    )
                }
                is MdBlock.Paragraph -> Text(
                    rememberInline(block.text, scheme.primary, scheme.surfaceContainerHigh),
                    style = MaterialTheme.typography.bodyMedium,
                    color = scheme.onSurface,
                )
                is MdBlock.Bullet -> Row(Modifier.padding(start = 8.dp)) {
                    Text("\u2022", color = scheme.primary, modifier = Modifier.width(18.dp))
                    Text(
                        rememberInline(block.text, scheme.primary, scheme.surfaceContainerHigh),
                        style = MaterialTheme.typography.bodyMedium,
                        color = scheme.onSurface,
                    )
                }
                is MdBlock.TableRow -> Surface(
                    shape = RoundedCornerShape(12.dp),
                    color = if (block.header) scheme.secondaryContainer else scheme.surfaceContainer,
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        block.cells.forEachIndexed { index, cell ->
                            val emphasised = index == 0 || block.header
                            Text(
                                rememberInline(cell, scheme.primary, scheme.surfaceContainerHigh),
                                style = if (emphasised) MaterialTheme.typography.titleSmall else MaterialTheme.typography.bodySmall,
                                color = if (block.header) scheme.onSecondaryContainer else scheme.onSurface,
                            )
                        }
                    }
                }
                MdBlock.Rule -> HorizontalDivider(color = scheme.outlineVariant)
            }
        }
    }
}
