package com.hexadecinull.vineos.domain

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class AndroidTuningTest {
    private val pkg = "com.hexadecinull.vineos"

    private fun ids(sdk: Int) = AndroidTuning.steps(sdk, pkg).map { it.id }

    @Test
    fun `android 11 has no phantom process limit to lift`() {
        assertThat(ids(30)).containsExactly("idle", "background", "standby").inOrder()
    }

    @Test
    fun `android 12 raises the phantom limit through device config and stops the sync that would undo it`() {
        val phantom = AndroidTuning.steps(31, pkg).first()
        assertThat(phantom.id).isEqualTo("phantom")
        assertThat(phantom.command).contains("set_sync_disabled_for_tests persistent")
        assertThat(phantom.command).contains("max_phantom_processes 2147483647")
    }

    @Test
    fun `android 12L and newer use the global setting`() {
        for (sdk in listOf(32, 33, 34, 35, 36)) {
            assertThat(AndroidTuning.steps(sdk, pkg).first().command)
                .isEqualTo("settings put global settings_enable_monitor_phantom_procs false")
        }
    }

    @Test
    fun `the package is whitelisted for idle and background`() {
        val commands = AndroidTuning.steps(34, pkg).map { it.command }
        assertThat(commands).contains("cmd deviceidle whitelist +$pkg")
        assertThat(commands).contains("cmd appops set $pkg RUN_ANY_IN_BACKGROUND allow")
    }

    @Test
    fun `a package name that could carry a command is refused`() {
        var refused = false
        try {
            AndroidTuning.steps(34, "com.x; rm -rf /")
        } catch (_: IllegalArgumentException) {
            refused = true
        }
        assertThat(refused).isTrue()
    }

    @Test
    fun `the script keeps every step even when one fails`() {
        val script = AndroidTuning.script(AndroidTuning.steps(34, pkg))
        assertThat(script.split(" ; ")).hasSize(4)
    }

    @Test
    fun `only android 14 and newer point to the developer options toggle`() {
        assertThat(AndroidTuning.needsDeveloperToggle(33)).isFalse()
        assertThat(AndroidTuning.needsDeveloperToggle(34)).isTrue()
    }
}
