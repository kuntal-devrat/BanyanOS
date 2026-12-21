package com.hexadecinull.vineos.data.models

/** Open-source translation/runtime layers downloaded on-demand only when a guest OS/ROM requires them. */
data class RuntimeLayer(
    val id: String,
    val displayName: String,
    val role: String,
    val license: String,
    val sourceRepo: String,
    val downloadUrl: String = "",
    val sha256: String = "",
    val sizeBytes: Long = 0L,
    val requiredFor: Set<GuestOsType>,
)

/**
 * Currently focused strictly on Android 4.4.2 KitKat (armeabi-v7a) via Dynarmic A32->ARM64 JIT.
 * x86 ROMs/emulators are excluded; more ARM OS tiles will be re-added after Android 4 is complete.
 */
object RuntimeLayerCatalog {
    val all: List<RuntimeLayer> = listOf(
        RuntimeLayer(
            id = "dynarmic-a32",
            displayName = "Dynarmic ARM32 JIT (Azahar fork)",
            role = "Fast ARM32/Thumb-2/VFP/NEON -> ARM64 JIT for near-native Android 4.4.2 KitKat (armeabi-v7a)",
            license = "0BSD / Permissive",
            sourceRepo = "https://github.com/azahar-emu/dynarmic",
            requiredFor = setOf(GuestOsType.ANDROID_LEGACY),
        ),
        RuntimeLayer(
            id = "qemu-arm-user",
            displayName = "QEMU ARM User-Mode",
            role = "Compatibility fallback for 32-bit ARM KitKat binaries on arm64-only chips",
            license = "GPL-2.0+",
            sourceRepo = "https://github.com/qemu/qemu",
            requiredFor = emptySet(),
        ),
    )

    /** Returns only the layers needed for a given guest OS, keeping base installs small. */
    fun layersFor(osType: GuestOsType, hostSupports32Bit: Boolean = true): List<RuntimeLayer> {
        val required = all.filter { osType in it.requiredFor }.toMutableList()
        if (osType == GuestOsType.ANDROID && !hostSupports32Bit) {
            all.firstOrNull { it.id == "qemu-arm-user" }?.let(required::add)
        }
        return required
    }
}
