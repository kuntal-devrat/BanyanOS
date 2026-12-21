package com.hexadecinull.vineos.ui.components

import android.content.Context
import android.content.Intent
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.FileProvider
import com.hexadecinull.vineos.data.models.LogLevel
import com.hexadecinull.vineos.util.LogEntry
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

private val ansiPattern = Regex("\u001B\\[[0-9;?]*[ -/]*[@-~]|\u001B\\][^\u0007\u001B]*(?:\u0007|\u001B\\\\)|\u001B[@-Z\\\\-_]")
private val unsafeName = Regex("[^A-Za-z0-9._-]")
private val clockFormat = ThreadLocal<SimpleDateFormat>()

/** Removes terminal colour and cursor sequences and carriage returns from [text]. */
fun stripAnsi(text: String): String {
    if (text.indexOf('\u001B') < 0 && text.indexOf('\r') < 0) return text
    return ansiPattern.replace(text, "").replace("\r\n", "\n").replace("\r", "")
}

fun logClock(time: Long): String {
    val f = clockFormat.get() ?: SimpleDateFormat("HH:mm:ss.SSS", Locale.US).also { clockFormat.set(it) }
    return f.format(Date(time))
}

/** Appends [text] and marks every case insensitive occurrence of [query] with [mark]. */
fun AnnotatedString.Builder.appendMarked(text: String, query: String, mark: SpanStyle) {
    if (query.isEmpty()) {
        append(text)
        return
    }
    var from = 0
    while (true) {
        val at = text.indexOf(query, from, ignoreCase = true)
        if (at < 0) break
        append(text.substring(from, at))
        withStyle(mark) { append(text.substring(at, at + query.length)) }
        from = at + query.length
    }
    append(text.substring(from))
}

/** Writes [text] to the shared cache folder and returns a send intent for it, or null when that fails. */
fun shareTextIntent(context: Context, name: String, text: String): Intent? = runCatching {
    val dir = File(context.cacheDir, "logs").apply { mkdirs() }
    dir.listFiles()?.filter { it.name.startsWith("share-") }?.forEach { it.delete() }
    val file = File(dir, "share-" + name.replace(unsafeName, "_"))
    file.writeText(text)
    val uri = FileProvider.getUriForFile(context, context.packageName + ".files", file)
    Intent(Intent.ACTION_SEND)
        .setType("text/plain")
        .putExtra(Intent.EXTRA_STREAM, uri)
        .putExtra(Intent.EXTRA_SUBJECT, "BanyanOS $name")
        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
}.getOrNull()

fun launchShare(context: Context, intent: Intent) {
    context.startActivity(Intent.createChooser(intent, null))
}

/** One log line. Only redraws when its own entry, the search text or a display option changes. */
@Composable
fun LogLine(
    entry: LogEntry,
    query: String,
    timestamps: Boolean,
    wrap: Boolean,
    current: Boolean,
    onClick: (LogEntry) -> Unit,
    modifier: Modifier = Modifier,
) {
    val scheme = MaterialTheme.colorScheme
    val levelColor = when (entry.level) {
        LogLevel.ERROR -> scheme.error
        LogLevel.WARN -> scheme.tertiary
        LogLevel.INFO -> scheme.primary
        LogLevel.DEBUG -> scheme.secondary
        LogLevel.VERBOSE -> scheme.outline
    }
    val dim = scheme.onSurfaceVariant
    val tagColor = scheme.secondary
    val markBg = scheme.tertiaryContainer
    val markFg = scheme.onTertiaryContainer
    val text: AnnotatedString = remember(entry.id, query, timestamps, levelColor, dim, tagColor, markBg, markFg) {
        val mark = SpanStyle(background = markBg, color = markFg)
        buildAnnotatedString {
            if (timestamps) {
                withStyle(SpanStyle(color = dim)) { append(logClock(entry.time)) }
                append(' ')
            }
            withStyle(SpanStyle(color = levelColor, fontWeight = FontWeight.Bold)) { append(entry.level.tag.toString()) }
            append(' ')
            withStyle(SpanStyle(color = tagColor)) { appendMarked(entry.tag, query, mark) }
            append(' ')
            appendMarked(entry.message, query, mark)
        }
    }
    val rowModifier = if (current) modifier.background(scheme.secondaryContainer) else modifier
    Text(
        text = text,
        color = scheme.onSurface,
        softWrap = wrap,
        style = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 11.sp, lineHeight = 15.sp),
        modifier = rowModifier.clickable { onClick(entry) }.padding(vertical = 1.dp),
    )
}
