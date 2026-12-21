package com.hexadecinull.vineos.data.models

import java.security.SecureRandom
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json

/** The device identity apps inside the guest see. Empty fields stay as the ROM has them, the phone is never changed. */
@Serializable
data class DeviceSpoof(
    val enabled: Boolean = false,
    val brand: String = "",
    val manufacturer: String = "",
    val model: String = "",
    val device: String = "",
    val name: String = "",
    val marketName: String = "",
    val board: String = "",
    val platform: String = "",
    val fingerprint: String = "",
    val autoFingerprint: Boolean = true,
    val buildId: String = "",
    val displayId: String = "",
    val incremental: String = "",
    val securityPatch: String = "",
    val serial: String = "",
    val androidId: String = "",
    val deviceName: String = "",
) {
    /** The fingerprint to use: the typed one, or one built from brand, name and device when auto mode is on and all three are filled. */
    fun resolvedFingerprint(androidRelease: String): String {
        if (fingerprint.isNotBlank()) return fingerprint
        if (!autoFingerprint || brand.isBlank() || name.isBlank() || device.isBlank()) return ""
        val build = buildId.ifBlank { "AP4A.250105.002" }
        val inc = incremental.ifBlank { "12650000" }
        return "${brand.lowercase()}/$name/$device:$androidRelease/$build/$inc:user/release-keys"
    }

    /** "spoof.key=value" arguments for the helper. Control characters and non ASCII text are dropped, since they end up in build.prop. */
    fun toWireArgs(androidRelease: String): List<String> {
        if (!enabled) return emptyList()
        val pairs = listOf(
            "brand" to brand,
            "manufacturer" to manufacturer,
            "model" to model,
            "device" to device,
            "name" to name,
            "marketname" to marketName,
            "board" to board,
            "platform" to platform,
            "fingerprint" to resolvedFingerprint(androidRelease),
            "build_id" to buildId,
            "display_id" to displayId,
            "incremental" to incremental,
            "security_patch" to securityPatch,
            "serial" to serial,
        )
        return pairs.filter { it.second.isNotBlank() && isValidValue(it.second.trim()) }.map { "spoof.${it.first}=${it.second.trim()}" }
    }

    /** Fills every field from a ready made phone and clears the fingerprint so it is rebuilt. */
    fun withPreset(preset: DevicePreset): DeviceSpoof = copy(
        enabled = true,
        brand = preset.brand,
        manufacturer = preset.manufacturer,
        model = preset.model,
        device = preset.device,
        name = preset.name,
        marketName = preset.marketName,
        board = preset.board,
        platform = preset.platform,
        fingerprint = "",
        autoFingerprint = true,
        deviceName = preset.marketName.ifBlank { preset.model },
    )

    /** New random serial and Android ID, so the guest does not look like a copy of another instance. */
    fun withFreshIdentifiers(random: SecureRandom = SecureRandom()): DeviceSpoof = copy(
        serial = randomChars(random, SERIAL_ALPHABET, 12),
        androidId = randomChars(random, HEX_ALPHABET, 16),
    )

    companion object {
        private const val SERIAL_ALPHABET = "0123456789ABCDEFGHJKLMNPQRSTUVWXYZ"
        private const val HEX_ALPHABET = "0123456789abcdef"

        private fun randomChars(random: SecureRandom, alphabet: String, length: Int): String =
            buildString(length) { repeat(length) { append(alphabet[random.nextInt(alphabet.length)]) } }

        /** An Android ID is 16 lower case hex digits. */
        fun isValidAndroidId(value: String): Boolean = value.length == 16 && value.all { it in HEX_ALPHABET }

        /** Printable ASCII only, 91 characters at most. Empty counts as valid, meaning "not set". */
        fun isValidValue(value: String): Boolean =
            value.isEmpty() || (value.length <= 91 && value.all { it.code in 0x20..0x7e } && value == value.trim())
    }
}

/** A real phone's build properties, used to fill a spoof in one tap. */
data class DevicePreset(
    val label: String,
    val brand: String,
    val manufacturer: String,
    val model: String,
    val device: String,
    val name: String,
    val marketName: String,
    val board: String,
    val platform: String,
)

/** Built in presets. The strings are real values from retail devices. */
object DevicePresets {
    val all: List<DevicePreset> = listOf(
        DevicePreset("Google Pixel 9 Pro", "google", "Google", "Pixel 9 Pro", "caiman", "caiman", "Pixel 9 Pro", "caiman", "gs4"),
        DevicePreset("Google Pixel 8", "google", "Google", "Pixel 8", "shiba", "shiba", "Pixel 8", "shiba", "zuma"),
        DevicePreset(
            "Samsung Galaxy S24 Ultra",
            "samsung",
            "samsung",
            "SM-S928B",
            "e3q",
            "e3qxxx",
            "Galaxy S24 Ultra",
            "pineapple",
            "pineapple",
        ),
        DevicePreset(
            "Samsung Galaxy S23 Ultra",
            "samsung",
            "samsung",
            "SM-S918B",
            "dm3q",
            "dm3qxxx",
            "Galaxy S23 Ultra",
            "kalama",
            "kalama",
        ),
        DevicePreset("Xiaomi 14", "Xiaomi", "Xiaomi", "23127PN0CG", "houji", "houji_global", "Xiaomi 14", "pineapple", "pineapple"),
        DevicePreset("POCO F6", "POCO", "Xiaomi", "24069PC21G", "peridot", "peridot_global", "POCO F6", "peridot", "parrot"),
        DevicePreset("OnePlus 12", "OnePlus", "OnePlus", "CPH2573", "waffle", "CPH2573", "OnePlus 12", "pineapple", "pineapple"),
    )
}

/** Per instance overrides, saved as JSON in the instance row. A blank or negative value means "use the app wide default". */
@Serializable
data class InstanceSettings(
    val gpu: String = "",
    val engine: String = "",
    val perf: String = "",
    val fpsCap: Int = -1,
    val ashmemShim: Boolean = true,
    val network: String = "",
    val timezone: String = "",
    val bootTimeoutSeconds: Int = 0,
    val launchPackage: String = "",
    val hvBackend: String = "",
    val resolution: String = "",
    val dpi: Int = 0,
    val bootArgs: String = "",
    val zramMb: Int = -1,
    val shutdownGraceSeconds: Int = -1,
    val spoof: DeviceSpoof = DeviceSpoof(),
    val osType: String = "",
    val guestBackend: String = "",
    val imageFormat: String = "",
) {
    /** This instance's backend, or [default] when none is set. */
    fun gpuBackend(default: GpuBackend): GpuBackend = if (gpu.isBlank()) default else GpuBackend.fromName(gpu)

    /** This instance's engine, or [default] when none is set. */
    fun engineMode(default: EngineMode): EngineMode = if (engine.isBlank()) default else EngineMode.fromName(engine)

    /** This instance's hypervisor launcher, or [default] when none is set. */
    fun hvBackend(default: HvBackend): HvBackend = if (hvBackend.isBlank()) default else HvBackend.fromName(hvBackend)

    /** This instance's guest resolution limit, or [default] when none is set. */
    fun guestResolution(default: GuestResolution): GuestResolution =
        if (resolution.isBlank()) default else GuestResolution.fromName(resolution)

    /** The guest memory compression size in MB, or [default] when it is negative. Zero turns it off. */
    fun effectiveZramMb(default: Int): Int = if (zramMb < 0) default else zramMb

    /** Seconds to wait for a clean shutdown before the guest is killed, or [default] when it is negative. */
    fun effectiveShutdownGrace(default: Int): Int = if (shutdownGraceSeconds < 0) default else shutdownGraceSeconds

    /** This instance's performance profile, or [default] when none is set. */
    fun perfProfile(default: PerfProfile): PerfProfile = if (perf.isBlank()) default else PerfProfile.fromName(perf)

    /** This instance's frame rate cap, or [default] when it is negative. */
    fun effectiveFpsCap(default: Int): Int = if (fpsCap < 0) default else fpsCap

    /** The JSON stored in the database. */
    fun encode(): String = codec.encodeToString(InstanceSettings.serializer(), this)

    companion object {
        private val codec = Json {
            ignoreUnknownKeys = true
            encodeDefaults = true
            isLenient = true
        }

        /** Never throws. Broken or empty text gives the defaults, and unknown keys from newer versions are ignored. */
        fun decode(raw: String): InstanceSettings {
            if (raw.isBlank()) return InstanceSettings()
            return runCatching { codec.decodeFromString(InstanceSettings.serializer(), raw) }.getOrDefault(InstanceSettings())
        }
    }
}
