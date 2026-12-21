package com.hexadecinull.vineos.ui.debug

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.BugReport
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Description
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.RestartAlt
import androidx.compose.material.icons.filled.Schedule
import androidx.compose.material.icons.filled.Security
import androidx.compose.material.icons.filled.Share
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Stop
import androidx.compose.material.icons.filled.Warning
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.hexadecinull.vineos.util.VineLog
import com.hexadecinull.vineos.ui.components.SectionLabel
import com.hexadecinull.vineos.ui.components.SettingsChoiceRow
import com.hexadecinull.vineos.ui.components.SettingsDivider
import com.hexadecinull.vineos.ui.components.SettingsGroup
import com.hexadecinull.vineos.ui.components.SettingsRow
import com.hexadecinull.vineos.ui.components.SettingsSwitchRow
import com.hexadecinull.vineos.ui.components.VineScaffold
import com.hexadecinull.vineos.ui.components.launchShare
import kotlinx.coroutines.launch

private val TIMEOUT_SCALES = listOf(1, 2, 4, 8, 16)
private val BOOT_TIMEOUTS = listOf(30, 60, 120, 300, 600, 900)
private val PRESENTERS = listOf(-1, 0, 1, 2)
private val BACKENDS = listOf(-1, 0, 1, 2)
private val HIDDEN_API_MODES = listOf(0, 1, 2, 3)

private fun backendLabel(code: Int): String = when (code) {
    0 -> "Android virtualization framework"
    1 -> "crosvm as root"
    2 -> "Userland engine (experimental)"
    else -> "Follow the engine setting"
}

private fun hiddenApiLabel(code: Int): String = when (code) {
    1 -> "Library only"
    2 -> "Global setting only"
    3 -> "Off"
    else -> "Automatic"
}

private fun presenterLabel(code: Int): String = when (code) {
    0 -> "Software"
    1 -> "OpenGL ES"
    2 -> "Vulkan"
    else -> "Follow the instance setting"
}

@Composable
fun DebugSettingsScreen(onBack: () -> Unit, modifier: Modifier = Modifier) {
    val vm: DebugViewModel = hiltViewModel()
    val debug by vm.debug.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val scope = rememberCoroutineScope()

    VineScaffold(title = "Debug settings", onBack = onBack, modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(bottom = 32.dp),
        ) {
            Text(
                "Shown while developer mode is on. These switches change how the engine behaves for testing. English only.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 24.dp, vertical = 8.dp),
            )

            SectionLabel("Logging")
            SettingsGroup {
                SettingsSwitchRow(
                    Icons.Filled.Description,
                    "Verbose logging",
                    debug.verboseLogging,
                    { v -> vm.update { it.copy(verboseLogging = v) } },
                    "Overrides the log level and records every verbose line",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Code,
                    "Log helper traffic",
                    debug.logHelperTraffic,
                    { v -> vm.update { it.copy(logHelperTraffic = v) } },
                    "Every request and reply between the app and the helper, truncated to 300 characters",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Code,
                    "Log the guest console",
                    debug.logGuestConsole,
                    { v -> vm.update { it.copy(logGuestConsole = v) } },
                    "Copies the guest serial console into the app log",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Code,
                    "Log screen link traffic",
                    debug.logLinkTraffic,
                    { v -> vm.update { it.copy(logLinkTraffic = v) } },
                    "Frame and input messages on the VineLink channel, very noisy",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Code,
                    "Log host commands",
                    debug.logHostCommands,
                    { v -> vm.update { it.copy(logHostCommands = v) } },
                    "Every shell command run with root or Shizuku, cut to 300 characters",
                )
                SettingsDivider()
                SettingsRow(
                    Icons.Filled.BugReport,
                    "Write one line per level",
                    subtitle = "Checks the colors and filters of the log viewer",
                    onClick = { vm.logTestLines() },
                )
                SettingsDivider()
                SettingsRow(Icons.Filled.Delete, "Clear the log buffer", subtitle = null, onClick = { vm.clearLogs() })
            }

            SectionLabel("Engine behavior")
            SettingsGroup {
                SettingsSwitchRow(
                    Icons.Filled.Security,
                    "Skip device spoofing",
                    debug.skipSpoof,
                    { v -> vm.update { it.copy(skipSpoof = v) } },
                    "Starts every instance with its real build.prop and skips the post boot identity commands",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Info,
                    "Probe namespaces before every start",
                    debug.forceShizukuProbeOnStart,
                    { v -> vm.update { it.copy(forceShizukuProbeOnStart = v) } },
                    "Runs the Shizuku namespace test first and writes the result to the log",
                )
                SettingsDivider()
                SettingsChoiceRow(
                    Icons.Filled.Speed,
                    "Helper timeout multiplier",
                    TIMEOUT_SCALES,
                    debug.helperCommandTimeoutScale,
                    { "x$it" },
                    { v -> vm.update { it.copy(helperCommandTimeoutScale = v) } },
                )
                SettingsDivider()
                SettingsChoiceRow(
                    Icons.Filled.Schedule,
                    "Boot timeout",
                    BOOT_TIMEOUTS,
                    debug.bootTimeoutSeconds,
                    { "$it s" },
                    { v -> vm.update { it.copy(bootTimeoutSeconds = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Warning,
                    "Simulate a helper failure",
                    debug.simulateHelperFailure,
                    { v -> vm.update { it.copy(simulateHelperFailure = v) } },
                    "Fails every start immediately so the error screens can be checked",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Schedule,
                    "Simulate a slow boot",
                    debug.simulateSlowBoot,
                    { v -> vm.update { it.copy(simulateSlowBoot = v) } },
                    "Waits 8 seconds before the start command is sent",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Warning,
                    "Strict mode",
                    debug.strictMode,
                    { v -> vm.update { it.copy(strictMode = v) } },
                    "Logs disk and network access on the main thread and leaked resources",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Stop,
                    "Disable the foreground service",
                    debug.disableForegroundService,
                    { v -> vm.update { it.copy(disableForegroundService = v) } },
                    "Instances then run only while the app process lives",
                )
            }

            SectionLabel("Hypervisor")
            SettingsGroup {
                SettingsChoiceRow(
                    Icons.Filled.Speed,
                    "Force the backend",
                    BACKENDS,
                    debug.hvForceBackend,
                    { backendLabel(it) },
                    { v -> vm.update { it.copy(hvForceBackend = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Warning,
                    "Skip the capability checks",
                    debug.hvSkipCapabilityGate,
                    { v -> vm.update { it.copy(hvSkipCapabilityGate = v) } },
                    "Tries to start even when the probe says the phone cannot, so the real error shows",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Warning,
                    "Simulate no hypervisor",
                    debug.simulateNoHypervisor,
                    { v -> vm.update { it.copy(simulateNoHypervisor = v) } },
                    "The probe reports no hypervisor devices and no virtualization framework",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Warning,
                    "Simulate a blocked virtualization framework",
                    debug.simulateAvfBlocked,
                    { v -> vm.update { it.copy(simulateAvfBlocked = v) } },
                    "The probe reports the feature missing and the permissions not granted",
                )
                SettingsDivider()
                SettingsChoiceRow(
                    Icons.Filled.Security,
                    "Hidden API access",
                    HIDDEN_API_MODES,
                    debug.hiddenApiMode,
                    { hiddenApiLabel(it) },
                    { v -> vm.update { it.copy(hiddenApiMode = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Info,
                    "Keep the run folders",
                    debug.retainRunDirs,
                    { v -> vm.update { it.copy(retainRunDirs = v) } },
                    "Leaves the files of each start in place after the guest stops",
                )
                SettingsDivider()
                DebugTextField(
                    debug.hvCrosvmPath,
                    "crosvm path",
                    "Empty uses /apex/com.android.virt/bin/crosvm",
                    singleLine = true,
                    error = null,
                ) { v -> vm.update { it.copy(hvCrosvmPath = v) } }
                SettingsDivider()
                DebugTextField(
                    debug.hvExtraCmdline,
                    "Extra kernel command line",
                    "Added to the end of the guest command line. Letters, digits and . _ = , : / @ + - only.",
                    singleLine = false,
                    error = null,
                ) { v -> vm.update { it.copy(hvExtraCmdline = v) } }
            }

            SectionLabel("Display and input")
            SettingsGroup {
                SettingsChoiceRow(
                    Icons.Filled.Speed,
                    "Force the renderer",
                    PRESENTERS,
                    debug.forcePresenter,
                    { presenterLabel(it) },
                    { v -> vm.update { it.copy(forcePresenter = v) } },
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Code,
                    "Trace the display link",
                    debug.traceDisplayLink,
                    { v -> vm.update { it.copy(traceDisplayLink = v) } },
                    "Logs the size and update count of the virtual machine screen every five seconds",
                )
                SettingsDivider()
                SettingsSwitchRow(
                    Icons.Filled.Warning,
                    "Disable the guest agent",
                    debug.disableGuestAgent,
                    { v -> vm.update { it.copy(disableGuestAgent = v) } },
                    "Virtual machines then take input through the screen link only, which checks the fallback path",
                )
            }

            SectionLabel("Access")
            SettingsGroup {
                SettingsSwitchRow(
                    Icons.Filled.Security,
                    "Simulate a refused root request",
                    debug.simulateRootDenied,
                    { v -> vm.update { it.copy(simulateRootDenied = v) } },
                    "The container engine fails as if the root manager said no, " +
                        "so the message and the virtual machine fallback can be checked",
                )
                SettingsDivider()
                SettingsRow(
                    Icons.Filled.Refresh,
                    "Run a root probe",
                    subtitle = "Asks for root now and logs the answer",
                    onClick = { vm.probeRoot() },
                )
                SettingsDivider()
                SettingsRow(Icons.Filled.Info, "Log the root managers found", subtitle = null, onClick = { vm.logRootManagers() })
                SettingsDivider()
                SettingsRow(
                    Icons.Filled.Info,
                    "Log the background tuning steps",
                    subtitle = "Only prints them, nothing is applied",
                    onClick = { vm.logTuningSteps() },
                )
                SettingsDivider()
                SettingsRow(Icons.Filled.Info, "Log the graphics probe", subtitle = null, onClick = { vm.logGpu() })
                SettingsDivider()
                SettingsRow(
                    Icons.Filled.Info,
                    "Run the engine self test",
                    subtitle = "Writes every engine check to the log",
                    onClick = { vm.logSelfTest() },
                )
            }

            SectionLabel("Extra guest properties")
            SettingsGroup {
                OutlinedTextField(
                    value = debug.extraGuestProps,
                    onValueChange = { v -> vm.update { it.copy(extraGuestProps = v) } },
                    label = { Text("name=value, one per line") },
                    supportingText = {
                        Text(
                            "Added to the guest default.prop on the next start. " +
                                "Names use letters, digits, dot, dash and underscore, 31 characters at most.",
                        )
                    },
                    textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace),
                    minLines = 3,
                    shape = RoundedCornerShape(16.dp),
                    modifier = Modifier.fillMaxWidth().padding(16.dp),
                )
            }

            SectionLabel("Tools")
            SettingsGroup {
                SettingsRow(
                    Icons.Filled.PlayArrow,
                    "Foreground service stress test",
                    subtitle = "Starts and stops the service six times in a row. " +
                        "This is the sequence that crashed 0.1.0 when the helper failed quickly",
                    onClick = { vm.stressService() },
                )
                SettingsDivider()
                SettingsRow(
                    Icons.Filled.Stop,
                    "Stop the helper now",
                    subtitle = "Shuts down the helper and every guest",
                    onClick = { vm.stopHelper() },
                )
                SettingsDivider()
                SettingsRow(Icons.Filled.Refresh, "Re-detect su", subtitle = null, onClick = { vm.recheckRoot() })
                SettingsDivider()
                SettingsRow(Icons.Filled.Refresh, "Refresh Shizuku status", subtitle = null, onClick = { vm.refreshShizuku() })
                SettingsDivider()
                SettingsRow(Icons.Filled.Info, "Write the device report to the log", subtitle = null, onClick = { vm.dumpReport() })
                SettingsDivider()
                SettingsRow(Icons.Filled.Info, "Write all settings to the log", subtitle = null, onClick = { vm.dumpSettings() })
            }

            SectionLabel("Reset")
            SettingsGroup {
                SettingsRow(
                    Icons.Filled.Share,
                    "Export diagnostics",
                    subtitle = "One text file with the device report, app log, helper log and last guest console",
                    onClick = { scope.launch { vm.exportIntent()?.let { launchShare(context, it) } } },
                )
                SettingsDivider()
                SettingsRow(
                    Icons.Filled.RestartAlt,
                    "Reset debug settings",
                    subtitle = "Restores only the switches on this screen",
                    onClick = { vm.resetDebugSettings() },
                )
                SettingsDivider()
                SettingsRow(
                    Icons.Filled.RestartAlt,
                    "Show onboarding again",
                    subtitle = "Next launch starts with the setup screens",
                    onClick = { vm.resetOnboarding() },
                )
                SettingsDivider()
                SettingsRow(
                    Icons.Filled.RestartAlt,
                    "Reset all settings",
                    subtitle = "Restores every app and debug setting to its default",
                    onClick = { vm.resetAllSettings() },
                )
            }
            FilledTonalButton(onClick = { vm.logTestLines() }, modifier = Modifier.padding(16.dp)) { Text("Log test lines") }
        }
    }
}

@Composable
private fun DebugTextField(value: String, label: String, hint: String, singleLine: Boolean, error: String?, onChange: (String) -> Unit) {
    OutlinedTextField(
        value = value,
        onValueChange = onChange,
        label = { Text(label) },
        supportingText = { Text(error ?: hint) },
        isError = error != null,
        textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace),
        singleLine = singleLine,
        minLines = 1,
        shape = RoundedCornerShape(16.dp),
        modifier = Modifier.fillMaxWidth().padding(16.dp),
    )
}
