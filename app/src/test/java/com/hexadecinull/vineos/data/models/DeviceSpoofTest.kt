package com.hexadecinull.vineos.data.models

import com.google.common.truth.Truth.assertThat
import java.security.SecureRandom
import org.junit.Test

class DeviceSpoofTest {
    @Test
    fun `nothing is sent when spoofing is off`() {
        assertThat(DeviceSpoof(enabled = false, model = "Pixel 9").toWireArgs("15")).isEmpty()
    }

    @Test
    fun `only filled fields are sent`() {
        val args = DeviceSpoof(enabled = true, brand = "google", model = "Pixel 9 Pro").toWireArgs("15")
        assertThat(args).containsExactly("spoof.brand=google", "spoof.model=Pixel 9 Pro")
    }

    @Test
    fun `values with control characters or non ascii are never sent`() {
        val spoof = DeviceSpoof(enabled = true, model = "bad\nvalue", brand = "caf\u00e9", manufacturer = "ok")
        assertThat(spoof.toWireArgs("15")).containsExactly("spoof.manufacturer=ok")
    }

    @Test
    fun `values are trimmed`() {
        val args = DeviceSpoof(enabled = true, model = " Pixel ").toWireArgs("15")
        assertThat(args).containsExactly("spoof.model=Pixel")
    }

    @Test
    fun `fingerprint is composed from the other fields`() {
        val spoof = DeviceSpoof(
            enabled = true,
            brand = "Google",
            name = "caiman",
            device = "caiman",
            buildId = "AP4A.1",
            incremental = "99",
        )
        assertThat(spoof.resolvedFingerprint("15")).isEqualTo("google/caiman/caiman:15/AP4A.1/99:user/release-keys")
        assertThat(spoof.toWireArgs("15")).contains("spoof.fingerprint=google/caiman/caiman:15/AP4A.1/99:user/release-keys")
    }

    @Test
    fun `an explicit fingerprint wins over the composed one`() {
        val spoof = DeviceSpoof(enabled = true, brand = "g", name = "n", device = "d", fingerprint = "custom/fp")
        assertThat(spoof.resolvedFingerprint("15")).isEqualTo("custom/fp")
    }

    @Test
    fun `no fingerprint is composed when it is turned off or fields are missing`() {
        assertThat(DeviceSpoof(brand = "g", name = "n", device = "d", autoFingerprint = false).resolvedFingerprint("15")).isEmpty()
        assertThat(DeviceSpoof(brand = "g").resolvedFingerprint("15")).isEmpty()
    }

    @Test
    fun `a preset fills the identity and enables spoofing`() {
        val preset = DevicePresets.all.first()
        val spoof = DeviceSpoof().withPreset(preset)
        assertThat(spoof.enabled).isTrue()
        assertThat(spoof.model).isEqualTo(preset.model)
        assertThat(spoof.deviceName).isNotEmpty()
        assertThat(spoof.fingerprint).isEmpty()
    }

    @Test
    fun `every preset passes validation`() {
        for (preset in DevicePresets.all) {
            val values = listOf(
                preset.brand,
                preset.manufacturer,
                preset.model,
                preset.device,
                preset.name,
                preset.marketName,
                preset.board,
                preset.platform,
            )
            assertThat(values.all { DeviceSpoof.isValidValue(it) && it.isNotBlank() }).isTrue()
        }
    }

    @Test
    fun `fresh identifiers have the right shape`() {
        val spoof = DeviceSpoof().withFreshIdentifiers(SecureRandom())
        assertThat(spoof.serial).hasLength(12)
        assertThat(DeviceSpoof.isValidAndroidId(spoof.androidId)).isTrue()
    }

    @Test
    fun `android id validation`() {
        assertThat(DeviceSpoof.isValidAndroidId("0123456789abcdef")).isTrue()
        assertThat(DeviceSpoof.isValidAndroidId("0123456789ABCDEF")).isFalse()
        assertThat(DeviceSpoof.isValidAndroidId("short")).isFalse()
        assertThat(DeviceSpoof.isValidAndroidId("0123456789abcdeg")).isFalse()
    }

    @Test
    fun `value validation matches the engine limits`() {
        assertThat(DeviceSpoof.isValidValue("")).isTrue()
        assertThat(DeviceSpoof.isValidValue("a".repeat(91))).isTrue()
        assertThat(DeviceSpoof.isValidValue("a".repeat(92))).isFalse()
        assertThat(DeviceSpoof.isValidValue("a\tb")).isFalse()
        assertThat(DeviceSpoof.isValidValue(" lead")).isFalse()
    }
}
