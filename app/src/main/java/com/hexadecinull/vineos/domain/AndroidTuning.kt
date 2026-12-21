package com.hexadecinull.vineos.domain

data class TuningStep(val id: String, val command: String)

data class TuningOutcome(val step: TuningStep, val exitCode: Int, val output: String) {
    val ok: Boolean get() = exitCode == 0
}

object AndroidTuning {
    private const val MAX_PHANTOM = "2147483647"
    private val PACKAGE = Regex("^[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z][A-Za-z0-9_]*)+$")

    const val SDK_PHANTOM_DEVICE_CONFIG = 31
    const val SDK_PHANTOM_SETTING = 32
    const val SDK_APPOPS = 28

    fun steps(sdk: Int, packageName: String): List<TuningStep> {
        require(PACKAGE.matches(packageName)) { "Not a package name: $packageName" }
        return buildList {
            when {
                sdk >= SDK_PHANTOM_SETTING ->
                    add(TuningStep("phantom", "settings put global settings_enable_monitor_phantom_procs false"))
                sdk == SDK_PHANTOM_DEVICE_CONFIG -> add(
                    TuningStep(
                        "phantom",
                        "/system/bin/device_config set_sync_disabled_for_tests persistent && " +
                            "/system/bin/device_config put activity_manager max_phantom_processes $MAX_PHANTOM",
                    ),
                )
            }
            add(TuningStep("idle", "cmd deviceidle whitelist +$packageName"))
            if (sdk >= SDK_APPOPS) {
                add(TuningStep("background", "cmd appops set $packageName RUN_ANY_IN_BACKGROUND allow"))
                add(TuningStep("standby", "am set-standby-bucket $packageName active"))
            }
        }
    }

    fun script(steps: List<TuningStep>): String = steps.joinToString(" ; ") { it.command }

    fun needsDeveloperToggle(sdk: Int): Boolean = sdk >= 34
}
