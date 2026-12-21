package com.hexadecinull.vineos.engine

/** What the native gate probe found, the first stage of the Userland engine (see app/src/main/cpp/userland). */
sealed interface UserlandState {
    data class Unsupported(val reason: String) : UserlandState

    data class Failed(val reason: String, val output: String = "") : UserlandState

    data class Done(val caps: UserlandCaps) : UserlandState

    fun describe(): String = when (this) {
        is Unsupported -> reason
        is Failed -> reason
        is Done -> caps.summary()
    }

    val passed: Boolean get() = this is Done && caps.passed
}

data class UserlandCaps(
    val arch: String,
    val kernel: String,
    val pageSize: Int?,
    val seccompMode: Int?,
    val seccompFilters: Int?,
    val seccompTrap: Boolean,
    val syscallUserDispatch: Boolean,
    val memfdCreate: Boolean,
    val pidfdOpen: Boolean,
    val processVmReadv: Boolean,
    val gateInstall: String,
    val checks: Map<String, String>,
    val emulatedCallNs: Long?,
    val result: String,
    val exitCode: Int?,
    val raw: String,
) {
    val failedChecks: List<String> get() = checks.filterValues { it != "ok" }.map { it.key + " (" + it.value + ")" }

    val passed: Boolean get() = result == "pass" && gateInstall == "ok" && checks.isNotEmpty() && failedChecks.isEmpty()

    fun summary(): String = when {
        passed -> "gate works, ${checks.size} checks passed" + (emulatedCallNs?.let { ", about $it ns per emulated call" } ?: "")
        gateInstall != "ok" && gateInstall.isNotEmpty() -> "the kernel refused the gate ($gateInstall)"
        failedChecks.isNotEmpty() -> "failed: " + failedChecks.joinToString(", ")
        else -> "the probe did not finish (" + UserlandProbeParse.exitText(exitCode) + ")"
    }
}

/** Parsers for the key=value lines libvine_uprobe prints, kept pure so they are tested without a phone. */
object UserlandProbeParse {
    private const val MAX_OUTPUT = 8000
    private const val SIGNAL_BASE = 128
    private const val SIGSYS = 31
    private const val EXIT_PREFIX = "exit="

    fun parse(output: String, exitCode: Int?): UserlandState {
        val values = LinkedHashMap<String, String>()
        for (line in output.take(MAX_OUTPUT).lineSequence()) {
            val eq = line.indexOf('=')
            if (eq > 0) values[line.substring(0, eq).trim()] = line.substring(eq + 1).trim()
        }
        if (values["vu_probe"] != "1") {
            return UserlandState.Failed("The probe printed nothing usable (" + exitText(exitCode) + ")", output.take(MAX_OUTPUT))
        }
        val checks = values.filterKeys { it.startsWith("check.") }.mapKeys { it.key.removePrefix("check.") }
        fun flag(key: String) = values[key] == "1"
        return UserlandState.Done(
            UserlandCaps(
                arch = values["arch"].orEmpty(),
                kernel = values["kernel"].orEmpty(),
                pageSize = values["page_size"]?.toIntOrNull(),
                seccompMode = values["seccomp_mode"]?.toIntOrNull(),
                seccompFilters = values["seccomp_filters"]?.toIntOrNull(),
                seccompTrap = flag("seccomp_trap"),
                syscallUserDispatch = flag("syscall_user_dispatch"),
                memfdCreate = flag("memfd_create"),
                pidfdOpen = flag("pidfd_open"),
                processVmReadv = flag("process_vm_readv"),
                gateInstall = values["gate_install"].orEmpty(),
                checks = checks,
                emulatedCallNs = values["emulated_call_ns"]?.toLongOrNull(),
                result = values["result"].orEmpty(),
                exitCode = exitCode,
                raw = output.take(MAX_OUTPUT),
            )
        )
    }

    fun exitText(exitCode: Int?): String = when {
        exitCode == null -> "it did not finish in time"
        exitCode == SIGNAL_BASE + SIGSYS -> "killed by SIGSYS, a seccomp rule ended it"
        exitCode > SIGNAL_BASE -> "killed by signal ${exitCode - SIGNAL_BASE}"
        else -> "exit code $exitCode"
    }

    fun serialize(output: String, exitCode: Int?): String = EXIT_PREFIX + (exitCode ?: "none") + "\n" + output

    fun parseSaved(text: String): UserlandState? {
        val newline = text.indexOf('\n')
        if (newline < 0 || !text.startsWith(EXIT_PREFIX)) return null
        val code = text.substring(EXIT_PREFIX.length, newline).toIntOrNull()
        return parse(text.substring(newline + 1), code)
    }
}
