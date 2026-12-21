package com.hexadecinull.vineos.ui.debug

import android.os.Build
import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.engine.banyan.BanyanEngine
import com.hexadecinull.vineos.util.VineLog
import javax.inject.Inject
import javax.inject.Singleton
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Builds the diagnostics text file users attach to a bug report. */
@Singleton
class DiagnosticsBundle @Inject constructor(
    private val banyan: BanyanEngine,
) {
    suspend fun build(logLines: Int = APP_LOG_LINES): String = withContext(Dispatchers.IO) {
        val log = VineLog.snapshot()
        buildString {
            appendLine("BanyanOS ${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE}) ${if (BuildConfig.DEBUG) "debug" else "release"}")
            appendLine(
                "Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT}), ${Build.MANUFACTURER} ${Build.MODEL} (${Build.DEVICE})",
            )
            appendLine("Kernel ${System.getProperty("os.version")}")
            appendLine("ABIs ${Build.SUPPORTED_ABIS.joinToString()}")
            section("Banyan Engine report")
            appendLine(runCatching { banyan.diagnosticReport() }.getOrElse { "Report failed: ${it.message}" })
            VineLog.previousCrash()?.let {
                section("Last crash")
                appendLine(it)
            }
            section("App log, last $logLines lines")
            append(VineLog.export(log.takeLast(logLines)))
            section("Guest console, last run")
            append(VineLog.export(VineLog.guestConsole()))
        }
    }

    private fun StringBuilder.section(title: String) {
        appendLine()
        appendLine("==== $title ====")
    }

    private companion object {
        const val APP_LOG_LINES = 3000
    }
}
