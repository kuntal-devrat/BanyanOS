package com.hexadecinull.vineos.data.models

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class InstanceSettingsTest {
    @Test
    fun `settings survive an encode and decode round trip`() {
        val original = InstanceSettings(
            gpu = GpuBackend.VULKAN.name,
            perf = PerfProfile.PERFORMANCE.name,
            fpsCap = 60,
            network = "none",
            timezone = "Europe/Paris",
            launchPackage = "com.example.app",
            spoof = DeviceSpoof(enabled = true, model = "Pixel 9", androidId = "0123456789abcdef"),
        )
        assertThat(InstanceSettings.decode(original.encode())).isEqualTo(original)
    }

    @Test
    fun `blank or broken json gives the defaults`() {
        assertThat(InstanceSettings.decode("")).isEqualTo(InstanceSettings())
        assertThat(InstanceSettings.decode("{not json")).isEqualTo(InstanceSettings())
    }

    @Test
    fun `unknown keys from a newer version are ignored`() {
        val decoded = InstanceSettings.decode("{\"fpsCap\":30,\"somethingNew\":true}")
        assertThat(decoded.fpsCap).isEqualTo(30)
    }

    @Test
    fun `empty overrides fall back to the global defaults`() {
        val settings = InstanceSettings()
        assertThat(settings.gpuBackend(GpuBackend.GLES)).isEqualTo(GpuBackend.GLES)
        assertThat(settings.perfProfile(PerfProfile.BATTERY)).isEqualTo(PerfProfile.BATTERY)
        assertThat(settings.effectiveFpsCap(45)).isEqualTo(45)
    }

    @Test
    fun `explicit overrides win over the global defaults`() {
        val settings = InstanceSettings(gpu = "VULKAN", perf = "PERFORMANCE", fpsCap = 0)
        assertThat(settings.gpuBackend(GpuBackend.GLES)).isEqualTo(GpuBackend.VULKAN)
        assertThat(settings.perfProfile(PerfProfile.BATTERY)).isEqualTo(PerfProfile.PERFORMANCE)
        assertThat(settings.effectiveFpsCap(45)).isEqualTo(0)
    }

    @Test
    fun `an unknown backend name falls back instead of crashing`() {
        assertThat(GpuBackend.fromName("nonsense")).isEqualTo(GpuBackend.AUTO)
        assertThat(PerfProfile.fromName(null)).isEqualTo(PerfProfile.BALANCED)
        assertThat(ThemeMode.fromName("x")).isEqualTo(ThemeMode.SYSTEM)
        assertThat(AccentColor.fromName("x")).isEqualTo(AccentColor.VINE)
        assertThat(PrivilegeMode.fromName("x")).isEqualTo(PrivilegeMode.AUTO)
    }

    @Test
    fun `wire values match what the helper understands`() {
        assertThat(GpuBackend.entries.map { it.wire }).containsExactly("auto", "gles", "vulkan", "software").inOrder()
        assertThat(PerfProfile.entries.map { it.wire }).containsExactly("battery", "balanced", "performance").inOrder()
    }
}
