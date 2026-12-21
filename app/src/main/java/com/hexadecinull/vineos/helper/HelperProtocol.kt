package com.hexadecinull.vineos.helper

import java.util.Base64

/** Answer to one request. [payload] is already unescaped. */
data class HelperReply(val ok: Boolean, val payload: String)

/** A message the helper sends without being asked, such as a state change. */
data class HelperEvent(val name: String, val fields: List<String>)

/** One parsed line from the helper: either a reply to a request or an event. */
sealed interface HelperMessage {
    data class Reply(val id: String, val reply: HelperReply) : HelperMessage

    data class Event(val event: HelperEvent) : HelperMessage
}

/** An installed guest app. The label falls back to the package name. */
data class GuestApp(val packageName: String, val label: String)

data class SnapshotInfo(val name: String, val sizeBytes: Long, val usedBytes: Long, val createdAtSec: Long)

/** What the helper reports about one instance. */
data class GuestStatus(val state: String, val initPid: Int, val bootSeen: Boolean, val canPause: Boolean, val error: String)

/** What `hv_status` reports about one hypervisor instance. */
data class HvStatus(val state: String, val pid: Int, val exitCode: Int, val logBytes: Long) {
    val running: Boolean get() = state == "running" || state == "booting" || state == "starting"
}

/** The text protocol shared with the native helper, tab separated fields with tabs, newlines and backslashes escaped. */
object HelperProtocol {
    const val HV_START = "hv_start"
    const val HV_STOP = "hv_stop"
    const val HV_KILL = "hv_kill"
    const val HV_CTL = "hv_ctl"
    const val HV_PROXY = "hv_proxy"
    const val HV_STATUS = "hv_status"
    const val HV_MAX_ARGS = 256
    const val HV_MAX_ARG_LENGTH = 4096
    const val HV_MAX_GRACE_SECONDS = 120
    private val hvInstancePattern = Regex("^[A-Za-z0-9_-]{1,64}$")
    private val hvProxyNames = setOf("frames", "agent", "logcat")

    private const val MAX_ICON_BYTES = 512 * 1024
    private val packagePattern = Regex("^[A-Za-z0-9_.]+$")
    private val pngMagic = byteArrayOf(0x89.toByte(), 0x50, 0x4E, 0x47)

    /** Makes a value safe to put in one tab separated field. */
    fun escape(text: String): String {
        val out = StringBuilder(text.length)
        for (c in text) {
            when (c) {
                '\n' -> out.append("\\n")
                '\r' -> out.append("\\r")
                '\t' -> out.append("\\t")
                '\\' -> out.append("\\\\")
                else -> out.append(c)
            }
        }
        return out.toString()
    }

    fun unescape(text: String): String {
        val out = StringBuilder(text.length)
        var i = 0
        while (i < text.length) {
            val c = text[i]
            if (c == '\\' && i + 1 < text.length) {
                i++
                out.append(
                    when (val n = text[i]) {
                        'n' -> '\n'
                        'r' -> '\r'
                        't' -> '\t'
                        else -> n
                    },
                )
            } else {
                out.append(c)
            }
            i++
        }
        return out.toString()
    }

    fun encodeRequest(id: String, command: String, args: List<String>): String =
        (listOf(id, command) + args.map(::escape)).joinToString("\t")

    /** A reply is "id, ok or err, payload", an event is "*, name, fields". Anything else is ignored. */
    fun parseLine(line: String): HelperMessage? {
        val fields = line.split('\t')
        if (fields.size < 2) return null
        if (fields[0] == "*") return HelperMessage.Event(HelperEvent(fields[1], fields.drop(2).map(::unescape)))
        if (fields.size < 3) return null
        return HelperMessage.Reply(fields[0], HelperReply(fields[1] == "ok", unescape(fields[2])))
    }

    /** Reads "key=value" lines. Lines without a key are skipped. */
    fun parseKeyValues(payload: String): Map<String, String> {
        val map = LinkedHashMap<String, String>()
        for (line in payload.lineSequence()) {
            val eq = line.indexOf('=')
            if (eq > 0) map[line.substring(0, eq)] = line.substring(eq + 1)
        }
        return map
    }

    private fun hvInstance(instance: String): String {
        require(hvInstancePattern.matches(instance)) { "The instance name is not valid for the helper" }
        return instance
    }

    private fun hvPath(path: String): String {
        require(
            path.startsWith("/") &&
                path.length <= HV_MAX_ARG_LENGTH &&
                path.none {
                    it.code < 0x20
                }
        ) { "The path is not valid for the helper" }
        return path
    }

    /** Arguments of `hv_start`: instance, run folder, log file, the number of arguments and then the arguments of the process. */
    fun hvStartArgs(instance: String, runDir: String, logPath: String, argv: List<String>): List<String> {
        require(argv.isNotEmpty() && argv.size <= HV_MAX_ARGS) { "The argument count is out of range" }
        require(argv.all { it.length <= HV_MAX_ARG_LENGTH && '\u0000' !in it }) { "An argument is too long or has a null character" }
        require(argv[0].startsWith("/")) { "The program must be an absolute path" }
        return listOf(hvInstance(instance), hvPath(runDir), hvPath(logPath), argv.size.toString()) + argv
    }

    fun hvStopArgs(instance: String, graceSeconds: Int, controlSocket: String): List<String> =
        listOf(hvInstance(instance), graceSeconds.coerceIn(0, HV_MAX_GRACE_SECONDS).toString(), hvPath(controlSocket))

    fun hvKillArgs(instance: String): List<String> = listOf(hvInstance(instance))

    fun hvCtlArgs(instance: String, pause: Boolean, controlSocket: String): List<String> =
        listOf(hvInstance(instance), if (pause) "suspend" else "resume", hvPath(controlSocket))

    fun hvProxyArgs(instance: String, name: String, cid: Int, port: Int, unixPath: String, ownerUid: Int): List<String> {
        require(name in hvProxyNames) { "The proxy name is not known" }
        require(cid >= 3 && port in 1..65535 && ownerUid >= 0) { "The proxy address is out of range" }
        return listOf(hvInstance(instance), name, cid.toString(), port.toString(), hvPath(unixPath), ownerUid.toString())
    }

    fun hvStatusArgs(instance: String): List<String> = listOf(hvInstance(instance))

    fun parseHvStatus(payload: String): HvStatus {
        val kv = parseKeyValues(payload)
        return HvStatus(
            state = kv["state"]?.trim().orEmpty().ifEmpty { "stopped" },
            pid = kv["pid"]?.trim()?.toIntOrNull() ?: -1,
            exitCode = kv["exit_code"]?.trim()?.toIntOrNull() ?: -1,
            logBytes = kv["log_bytes"]?.trim()?.toLongOrNull() ?: 0L,
        )
    }

    fun parseStatus(payload: String): GuestStatus {
        val kv = parseKeyValues(payload)
        return GuestStatus(
            state = kv["state"] ?: "stopped",
            initPid = kv["init_pid"]?.toIntOrNull() ?: -1,
            bootSeen = kv["boot"] == "1",
            canPause = kv["can_pause"] == "1",
            error = unescape(kv["error"].orEmpty()),
        )
    }

    /** Only letters, digits, dots and underscores. This is what keeps a package name from smuggling shell syntax into a command. */
    fun isValidPackageName(name: String): Boolean = name.length in 1..255 && packagePattern.matches(name)

    /** One "package TAB label" per line. Invalid names are dropped, duplicates collapse, and the list is sorted by label. */
    fun parseApps(payload: String): List<GuestApp> = payload.lineSequence()
        .map { it.trimEnd('\r') }
        .filter { it.isNotBlank() }
        .mapNotNull { line ->
            val parts = line.split('\t', limit = 2)
            val pkg = parts[0].trim()
            if (!isValidPackageName(pkg)) return@mapNotNull null
            GuestApp(pkg, parts.getOrNull(1)?.trim().orEmpty().ifEmpty { pkg })
        }
        .distinctBy { it.packageName }
        .sortedWith(compareBy({ it.label.lowercase() }, { it.packageName }))
        .toList()

    fun parseSnapshots(payload: String): List<SnapshotInfo> = payload.lineSequence()
        .mapNotNull { line ->
            val p = line.split('\t')
            if (p.size < 4 || p[0].isEmpty()) return@mapNotNull null
            SnapshotInfo(p[0], p[1].toLongOrNull() ?: 0L, p[2].toLongOrNull() ?: 0L, p[3].toLongOrNull() ?: 0L)
        }
        .sortedByDescending { it.createdAtSec }
        .toList()

    /** Accepts only a PNG of reasonable size, so a bad reply cannot feed junk to the image decoder. */
    fun decodeIcon(payload: String): ByteArray? {
        val text = payload.filterNot { it.isWhitespace() }
        if (text.isEmpty() || text.length > MAX_ICON_BYTES * 2) return null
        val bytes = runCatching { Base64.getDecoder().decode(text) }.getOrNull() ?: return null
        if (bytes.size < pngMagic.size || bytes.size > MAX_ICON_BYTES) return null
        for (i in pngMagic.indices) if (bytes[i] != pngMagic[i]) return null
        return bytes
    }
}
