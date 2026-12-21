package com.hexadecinull.vineos.util

import android.content.Context
import android.util.Log
import androidx.compose.runtime.Immutable
import com.hexadecinull.vineos.data.models.LogLevel
import java.io.File
import java.io.PrintWriter
import java.io.StringWriter
import java.text.SimpleDateFormat
import java.util.ArrayDeque
import java.util.Date
import java.util.Locale
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow

@Immutable
data class LogEntry(val id: Long, val time: Long, val level: LogLevel, val tag: String, val message: String) {
    fun format(): String = "${timeFormat().format(Date(time))} ${level.tag}/$tag: $message"

    companion object {
        private val formatter = ThreadLocal<SimpleDateFormat>()

        fun timeFormat(): SimpleDateFormat =
            formatter.get() ?: SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS", Locale.US).also { formatter.set(it) }
    }
}

object VineLog {
    const val CAPACITY = 6000
    const val MIN_CAPACITY = 500
    const val MAX_CAPACITY = 20000
    const val TAG_APP = "app"
    const val TAG_ACTION = "action"
    const val TAG_NATIVE = "native"
    const val TAG_HELPER = "helper"
    const val TAG_SHIZUKU = "shizuku"
    const val TAG_ENGINE = "engine"
    const val TAG_GUEST = "guest"
    const val TAG_VM = "vm"
    const val TAG_UI = "ui"

    private const val GUEST_CAPACITY = 2000
    private const val MAX_MESSAGE = 8000
    private const val MAX_FILE_BYTES = 512L * 1024
    private const val FILE_COUNT = 5
    private const val CRASH_LINES = 300
    private const val CURRENT_FILE = "vineos.log"
    private const val CRASH_FILE = "crash-last.txt"

    private val lock = Any()
    private val buffer = ArrayDeque<LogEntry>(CAPACITY)
    private val guestRing = ArrayDeque<LogEntry>(GUEST_CAPACITY)
    private var counter = 0L
    private val versionSeq = AtomicLong()
    private val _version = MutableStateFlow(0L)
    private val _live = MutableSharedFlow<LogEntry>(extraBufferCapacity = 256, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    private val writer = Executors.newSingleThreadExecutor { r -> Thread(r, "vine-log-writer").apply { isDaemon = true } }
    private val pending = ArrayList<String>()
    private val flushScheduled = AtomicBoolean(false)

    @Volatile
    var minLevel: LogLevel = LogLevel.INFO

    @Volatile
    var capacity: Int = CAPACITY
        private set

    @Volatile
    private var persistEnabled = false

    @Volatile
    private var requestedDir: File? = null

    @Volatile
    private var installedDir: File? = null

    @Volatile
    private var sessionRotated = false

    @Volatile
    private var hookInstalled = false

    /** Changes on every added line and on clear, which is what the Logs screen watches. */
    val version: StateFlow<Long> = _version

    /** Every entry that reaches the buffer, for readers that want a stream instead of snapshots. */
    val live: SharedFlow<LogEntry> = _live.asSharedFlow()

    fun v(tag: String, message: String) = log(LogLevel.VERBOSE, tag, message)

    fun d(tag: String, message: String) = log(LogLevel.DEBUG, tag, message)

    fun i(tag: String, message: String) = log(LogLevel.INFO, tag, message)

    fun w(tag: String, message: String, error: Throwable? = null) = log(LogLevel.WARN, tag, withError(message, error))

    fun e(tag: String, message: String, error: Throwable? = null) = log(LogLevel.ERROR, tag, withError(message, error))

    fun action(message: String) = log(LogLevel.INFO, TAG_ACTION, message)

    /** Adds a line produced by the native engine, keeping its own level. */
    fun native(line: String) {
        val level = when {
            line.startsWith("E/") || line.contains(" E ") -> LogLevel.ERROR
            line.startsWith("W/") || line.contains(" W ") -> LogLevel.WARN
            line.startsWith("D/") -> LogLevel.DEBUG
            line.startsWith("V/") -> LogLevel.VERBOSE
            else -> LogLevel.INFO
        }
        log(level, TAG_NATIVE, line)
    }

    /** Every other logging function ends up here. Guest console lines are also kept in their own ring whatever the level. */
    fun log(level: LogLevel, tag: String, message: String) {
        val shown = level.priority >= minLevel.priority
        val isGuest = tag == TAG_GUEST
        if (!shown && !isGuest) return
        val entry: LogEntry
        synchronized(lock) {
            entry = LogEntry(++counter, System.currentTimeMillis(), level, tag, message.take(MAX_MESSAGE))
            if (shown) {
                while (buffer.size >= capacity) buffer.pollFirst()
                buffer.addLast(entry)
            }
            if (isGuest) {
                if (guestRing.size >= GUEST_CAPACITY) guestRing.pollFirst()
                guestRing.addLast(entry)
            }
        }
        if (!shown) return
        _version.value = versionSeq.incrementAndGet()
        _live.tryEmit(entry)
        when (level) {
            LogLevel.VERBOSE -> Log.v(tag, entry.message)
            LogLevel.DEBUG -> Log.d(tag, entry.message)
            LogLevel.INFO -> Log.i(tag, entry.message)
            LogLevel.WARN -> Log.w(tag, entry.message)
            LogLevel.ERROR -> Log.e(tag, entry.message)
        }
        if (persistTarget() != null) {
            synchronized(pending) { pending.add(entry.format()) }
            if (flushScheduled.compareAndSet(false, true)) writer.execute { flush() }
        }
    }

    fun snapshot(): List<LogEntry> = synchronized(lock) { ArrayList(buffer) }

    /** The last guest console and logcat lines, kept even when the log level hides them from the main buffer. */
    fun guestConsole(): List<LogEntry> = synchronized(lock) { ArrayList(guestRing) }

    fun clear() {
        synchronized(lock) { buffer.clear() }
        _version.value = versionSeq.incrementAndGet()
    }

    /** Sets how many lines the in memory buffer keeps, within the allowed range. */
    fun setCapacity(lines: Int) {
        val value = lines.coerceIn(MIN_CAPACITY, MAX_CAPACITY)
        synchronized(lock) {
            capacity = value
            while (buffer.size > value) buffer.pollFirst()
        }
        _version.value = versionSeq.incrementAndGet()
    }

    fun tags(): List<String> = snapshot().map { it.tag }.distinct().sorted()

    /** Plain text for sharing, one formatted line per entry. */
    fun export(entries: List<LogEntry>): String = buildString(entries.size * 96) {
        entries.forEach { appendLine(it.format()) }
    }

    /** Starts the crash hook and keeps log files under filesDir/logs. */
    fun install(context: Context) {
        installedDir = File(context.filesDir, "logs").also { it.mkdirs() }
        if (hookInstalled) return
        hookInstalled = true
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, error ->
            runCatching { writeCrash(thread, error) }
            previous?.uncaughtException(thread, error)
        }
    }

    /** Turns file logging on with [dir] as a fallback folder, or off when it is null. */
    fun enableFile(dir: File?) {
        requestedDir = dir
        persistEnabled = dir != null
        val target = persistTarget() ?: return
        target.mkdirs()
        if (!sessionRotated) {
            sessionRotated = true
            writer.execute { runCatching { startSession(target) } }
        }
    }

    /** The log files on disk, newest first. */
    fun logFiles(): List<File> {
        val dir = installedDir ?: requestedDir ?: return emptyList()
        return (0 until FILE_COUNT).map { File(dir, fileName(it)) }.filter { it.isFile }
    }

    /** The report written when the app last crashed, or null. */
    fun previousCrash(): String? {
        val dir = installedDir ?: requestedDir ?: return null
        return runCatching { File(dir, CRASH_FILE).takeIf { it.isFile }?.readText() }.getOrNull()
    }

    private fun persistTarget(): File? = if (persistEnabled) installedDir ?: requestedDir else null

    private fun fileName(index: Int): String = if (index == 0) CURRENT_FILE else "vineos.$index.log"

    private fun flush() {
        flushScheduled.set(false)
        val lines = synchronized(pending) { ArrayList(pending).also { pending.clear() } }
        val dir = persistTarget()
        if (lines.isEmpty() || dir == null) return
        runCatching {
            val text = lines.joinToString("\n", postfix = "\n")
            val current = File(dir, CURRENT_FILE)
            if (current.length() + text.length > MAX_FILE_BYTES) rotate(dir)
            current.appendText(text)
        }
    }

    private fun startSession(dir: File) {
        val current = File(dir, CURRENT_FILE)
        if (current.isFile && current.length() > 0) rotate(dir)
    }

    private fun rotate(dir: File) {
        File(dir, fileName(FILE_COUNT - 1)).delete()
        for (index in FILE_COUNT - 2 downTo 0) {
            val from = File(dir, fileName(index))
            if (from.isFile) from.renameTo(File(dir, fileName(index + 1)))
        }
    }

    private fun writeCrash(thread: Thread, error: Throwable) {
        val dir = installedDir ?: requestedDir ?: return
        dir.mkdirs()
        val trace = StringWriter().also { error.printStackTrace(PrintWriter(it)) }.toString().take(20000)
        val tail = synchronized(lock) { buffer.toList().takeLast(CRASH_LINES) }
        val text = buildString {
            appendLine("Crash on thread ${thread.name} at ${LogEntry.timeFormat().format(Date())}")
            appendLine(trace)
            appendLine("---- last log lines ----")
            append(export(tail))
        }
        File(dir, CRASH_FILE).writeText(text)
    }

    private fun withError(message: String, error: Throwable?): String =
        if (error == null) message else message + ": " + error.javaClass.simpleName + (error.message?.let { " ($it)" } ?: "")
}
