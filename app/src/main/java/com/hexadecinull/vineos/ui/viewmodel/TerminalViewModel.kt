package com.hexadecinull.vineos.ui.viewmodel

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.data.models.VMStatus
import com.hexadecinull.vineos.data.repository.InstanceRepository
import com.hexadecinull.vineos.domain.VineVMManager
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.lifecycle.HiltViewModel
import javax.inject.Inject
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Where a command runs: inside the app, on the phone as the helper user, or inside a running guest. */
enum class TerminalTarget { APP, HOST, GUEST }

/** How a line of the terminal is drawn. */
enum class LineKind { INPUT, OUTPUT, ERROR, INFO }

data class TerminalLine(val kind: LineKind, val text: String)

/** The in app terminal. Keeps the transcript and the command history, and runs one command at a time on the chosen target. */
@HiltViewModel
class TerminalViewModel @Inject constructor(private val vm: VineVMManager, instances: InstanceRepository) : ViewModel() {
    private val _lines = MutableStateFlow<List<TerminalLine>>(emptyList())
    val lines: StateFlow<List<TerminalLine>> = _lines.asStateFlow()

    private val _running = MutableStateFlow(false)
    val running: StateFlow<Boolean> = _running.asStateFlow()

    private val _target = MutableStateFlow(TerminalTarget.APP)
    val target: StateFlow<TerminalTarget> = _target.asStateFlow()

    private val _instanceId = MutableStateFlow<String?>(null)
    val instanceId: StateFlow<String?> = _instanceId.asStateFlow()

    val instances: StateFlow<List<VMInstance>> = instances.observeAll()
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())

    private val history = ArrayDeque<String>()
    private var historyIndex = -1
    private var job: Job? = null

    @Volatile private var process: Process? = null

    fun selectTarget(target: TerminalTarget) {
        _target.value = target
    }

    fun selectInstance(id: String) {
        _instanceId.value = id
    }

    fun isInstanceUp(id: String?): Boolean = id != null && vm.statusFlow(id).value == VMStatus.RUNNING

    fun clear() {
        _lines.value = emptyList()
    }

    fun previousCommand(): String? {
        if (history.isEmpty()) return null
        historyIndex = (historyIndex + 1).coerceAtMost(history.size - 1)
        return history.elementAt(history.size - 1 - historyIndex)
    }

    fun nextCommand(): String {
        if (historyIndex <= 0) {
            historyIndex = -1
            return ""
        }
        historyIndex--
        return history.elementAt(history.size - 1 - historyIndex)
    }

    fun transcript(): String = _lines.value.joinToString("\n") { line ->
        when (line.kind) {
            LineKind.INPUT -> "$ " + line.text
            else -> line.text
        }
    }

    fun run(command: String) {
        val trimmed = command.trim()
        if (trimmed.isEmpty() || _running.value) return
        history.addLast(trimmed)
        while (history.size > 100) history.removeFirst()
        historyIndex = -1
        append(LineKind.INPUT, trimmed)
        VineLog.action("Terminal (${_target.value.name.lowercase()}): $trimmed")
        _running.value = true
        job = viewModelScope.launch(Dispatchers.IO) {
            try {
                when (_target.value) {
                    TerminalTarget.APP -> stream(ProcessBuilder("sh", "-c", trimmed).start())
                    TerminalTarget.HOST -> stream(vm.runHostCommand(trimmed))
                    TerminalTarget.GUEST -> runGuest(trimmed)
                }
            } catch (e: Exception) {
                append(LineKind.ERROR, e.message ?: e.javaClass.simpleName)
            } finally {
                process = null
                _running.value = false
            }
        }
    }

    /** Stops the running command. */
    fun cancel() {
        process?.let { runCatching { it.destroy() } }
        job?.cancel()
        _running.value = false
        append(LineKind.INFO, "^C")
    }

    private suspend fun runGuest(command: String) {
        val id = _instanceId.value
        if (id == null || !isInstanceUp(id)) {
            append(LineKind.ERROR, "No running instance is selected")
            return
        }
        val reply = vm.runGuestCommand(id, listOf("sh", "-c", command), 30_000)
        reply.payload.lines().forEach { append(if (reply.ok) LineKind.OUTPUT else LineKind.ERROR, it) }
    }

    private suspend fun stream(proc: Process) {
        process = proc
        coroutineScope {
            val out = async(Dispatchers.IO) { proc.inputStream.bufferedReader().forEachLine { append(LineKind.OUTPUT, it) } }
            val err = async(Dispatchers.IO) { proc.errorStream.bufferedReader().forEachLine { append(LineKind.ERROR, it) } }
            runCatching { proc.outputStream.close() }
            out.await()
            err.await()
        }
        val code = withContext(Dispatchers.IO) { proc.waitFor() }
        if (code != 0) append(LineKind.INFO, "exit $code")
    }

    private fun append(kind: LineKind, text: String) {
        _lines.value = (_lines.value + TerminalLine(kind, text)).takeLast(MAX_LINES)
    }

    override fun onCleared() {
        process?.let { runCatching { it.destroy() } }
    }

    companion object {
        private const val MAX_LINES = 4000
    }
}
