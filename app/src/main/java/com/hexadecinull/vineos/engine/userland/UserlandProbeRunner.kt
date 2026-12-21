package com.hexadecinull.vineos.engine.userland

import android.content.Context
import android.os.Build
import com.hexadecinull.vineos.engine.EngineTags
import com.hexadecinull.vineos.engine.UserlandProbeParse
import com.hexadecinull.vineos.engine.UserlandState
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.qualifiers.ApplicationContext
import java.io.File
import java.io.IOException
import java.util.concurrent.TimeUnit
import javax.inject.Inject
import javax.inject.Singleton
import kotlin.concurrent.thread
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Runs libvine_uprobe from the native library directory, as a normal app process, so the app's own seccomp policy applies to it. */
@Singleton
class UserlandProbeRunner @Inject constructor(@ApplicationContext private val context: Context) {
    private val saved = File(context.filesDir, SAVED_FILE)

    @Volatile private var last: UserlandState? = null

    @Volatile private var loaded = false

    /** The last result, from this run of the app or from an earlier one, null when the probe never ran. */
    fun lastState(): UserlandState? {
        if (!loaded) {
            loaded = true
            if (last == null) last = runCatching { saved.takeIf { it.isFile }?.readText()?.let(UserlandProbeParse::parseSaved) }.getOrNull()
        }
        return last
    }

    suspend fun run(): UserlandState = withContext(Dispatchers.IO) {
        val state = execute()
        loaded = true
        last = state
        state
    }

    private fun execute(): UserlandState {
        val exe = File(context.applicationInfo.nativeLibraryDir, EXECUTABLE)
        if (!exe.isFile) {
            saved.delete()
            val abi = Build.SUPPORTED_ABIS.firstOrNull().orEmpty().ifEmpty { "unknown" }
            return UserlandState.Unsupported("This build has no Userland gate for $abi, it exists for arm64-v8a and x86_64 only")
        }
        val process = try {
            ProcessBuilder(exe.path, "all").redirectErrorStream(true).start()
        } catch (e: IOException) {
            VineLog.w(EngineTags.ENGINE, "The Userland probe could not start", e)
            return UserlandState.Failed("The phone refused to start the probe: " + (e.message ?: "unknown error"))
        }
        val out = StringBuilder()
        val reader = thread(isDaemon = true, name = "vine-uprobe") {
            runCatching { process.inputStream.bufferedReader().forEachLine { keep(out, it) } }
        }
        val finished = process.waitFor(TIMEOUT_SECONDS, TimeUnit.SECONDS)
        if (!finished) process.destroyForcibly()
        reader.join(READER_JOIN_MS)
        val code = if (finished) process.exitValue() else null
        val text = synchronized(out) { out.toString() }
        runCatching { saved.writeText(UserlandProbeParse.serialize(text, code)) }
        val state = UserlandProbeParse.parse(text, code)
        VineLog.i(EngineTags.ENGINE, "Userland probe: " + state.describe())
        return state
    }

    private fun keep(out: StringBuilder, line: String) {
        synchronized(out) { if (out.length < MAX_OUTPUT) out.append(line).append('\n') }
    }

    private companion object {
        const val EXECUTABLE = "libvine_uprobe.so"
        const val SAVED_FILE = "userland_probe.txt"
        const val TIMEOUT_SECONDS = 20L
        const val READER_JOIN_MS = 500L
        const val MAX_OUTPUT = 8000
    }
}
