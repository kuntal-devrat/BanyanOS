package com.hexadecinull.vineos.data.models

/** Guest OS family supported by BanyanOS profiles and local imports. */
enum class GuestOsType(val id: String, val displayLabel: String, val shortLabel: String, val defaultEmoji: String) {
    ANDROID("android", "Android", "Android", "\uD83D\uDFE2"),
    ANDROID_LEGACY("android_legacy", "Android 4.x", "Android 4", "\uD83E\uDD16"),
    WINDOWS_APP("windows_app", "Windows Apps & Games", "Windows", "\uD83E\uDE9F"),
    WINDOWS_OS("windows_os", "Windows Desktop OS", "Windows VM", "\uD83D\uDCBB"),
    STEAMOS_CLIENT("steamos_client", "SteamOS / Steam", "SteamOS", "\uD83C\uDFAE"),
    STEAMOS_OS("steamos_os", "SteamOS Full ISO", "SteamOS VM", "\uD83D\uDD79\uFE0F"),
    ;

    val defaultBackend: GuestBackendKind
        get() = when (this) {
            ANDROID -> GuestBackendKind.HYPERVISOR_OR_CONTAINER
            ANDROID_LEGACY -> GuestBackendKind.TRANSLATION_LAYER
            WINDOWS_APP -> GuestBackendKind.TRANSLATION_LAYER
            WINDOWS_OS -> GuestBackendKind.EXTERNAL_VM
            STEAMOS_CLIENT -> GuestBackendKind.TRANSLATION_LAYER
            STEAMOS_OS -> GuestBackendKind.EXTERNAL_VM
        }

    companion object {
        fun fromId(id: String?): GuestOsType = entries.firstOrNull { it.id == id || it.name.equals(id, ignoreCase = true) } ?: ANDROID
    }
}

/** High-level execution backend recommended for each guest OS family. */
enum class GuestBackendKind(val id: String, val label: String, val badgeLabel: String) {
    HYPERVISOR_OR_CONTAINER("vine_native", "Banyan Engine (Rootless / Native)", "Native"),
    TRANSLATION_LAYER("translation_layer", "Translation Layer (Wine/Proton + Box64/FEX + Vulkan)", "Wine/FEX"),
    EXTERNAL_VM("full_vm", "Full-System VM (legacy kernel / ISO)", "Full VM"),
    ;

    companion object {
        fun fromId(id: String?): GuestBackendKind =
            entries.firstOrNull { it.id == id || it.name.equals(id, ignoreCase = true) } ?: HYPERVISOR_OR_CONTAINER
    }
}

/** Container/image formats supported by local ROM and image import. */
enum class ImageFormat(val id: String, val displayName: String, val extensions: List<String>) {
    VROM("vrom", "BanyanOS ROM (.vrom)", listOf(".vrom")),
    ISO("iso", "Bootable ISO (.iso)", listOf(".iso")),
    DISK_IMAGE("disk_image", "Disk image (.qcow2/.img/.raw)", listOf(".qcow2", ".img", ".raw")),
    ROOTFS_TAR("rootfs_tar", "Rootfs archive (.tar.*)", listOf(".tar.zst", ".tar.xz", ".tar.gz", ".tgz", ".tar")),
    ;

    companion object {
        fun fromId(id: String?): ImageFormat = entries.firstOrNull { it.id == id || it.name.equals(id, ignoreCase = true) } ?: VROM

        fun fromFileName(name: String): ImageFormat? {
            val lower = name.lowercase()
            return entries.firstOrNull { format -> format.extensions.any { lower.endsWith(it) } }
        }
    }
}

/** Pure recommendation describing the best performance/compatibility path for a non-stock guest OS. */
data class GuestOsRecommendation(
    val osType: GuestOsType,
    val backend: GuestBackendKind,
    val performanceLabel: String,
    val note: String,
)

object GuestOsPlanner {
    fun recommend(osType: GuestOsType, hostPrimaryAbi: String): GuestOsRecommendation {
        val isX86Host = hostPrimaryAbi == AbiCompat.X86_64 || hostPrimaryAbi == AbiCompat.X86
        return when (osType) {
            GuestOsType.ANDROID -> GuestOsRecommendation(
                osType = osType,
                backend = GuestBackendKind.HYPERVISOR_OR_CONTAINER,
                performanceLabel = "Near-native",
                note = "Uses Banyan Engine (rootless ARM64 seccomp / A32 Dynarmic JIT).",
            )
            GuestOsType.ANDROID_LEGACY -> GuestOsRecommendation(
                osType = osType,
                backend = GuestBackendKind.TRANSLATION_LAYER,
                performanceLabel = "Near-native (rootless)",
                note = "Runs Android 4.4.2 KitKat (armeabi-v7a) directly on Banyan Engine with the built-in " +
                    "Dynarmic ARM32→ARM64 JIT and fastmem_pointer. No root and no x86 kernel emulation needed.",
            )
            GuestOsType.WINDOWS_APP -> GuestOsRecommendation(
                osType = osType,
                backend = GuestBackendKind.TRANSLATION_LAYER,
                performanceLabel = if (isX86Host) "Native + Vulkan" else "Fast (JIT + Vulkan)",
                note = "Best for Windows games & apps: Linux glibc rootfs + GE-Proton/Wine + Box64/FEX + DXVK/VKD3D over Vulkan.",
            )
            GuestOsType.WINDOWS_OS -> GuestOsRecommendation(
                osType = osType,
                backend = GuestBackendKind.EXTERNAL_VM,
                performanceLabel = "Emulated (bring ISO)",
                note = "Full Windows ISO requires a system hypervisor/VM and a user-supplied Microsoft ISO. " +
                    "For games, prefer Windows Apps & Games (Wine/Proton + Box64/FEX).",
            )
            GuestOsType.STEAMOS_CLIENT -> GuestOsRecommendation(
                osType = osType,
                backend = GuestBackendKind.TRANSLATION_LAYER,
                performanceLabel = if (isX86Host) "Native + Vulkan" else "Fast (JIT + Vulkan)",
                note = "Best for Steam games: Linux glibc rootfs + GE-Proton/Steam + FEX/Box64 + DXVK/VKD3D over Vulkan.",
            )
            GuestOsType.STEAMOS_OS -> GuestOsRecommendation(
                osType = osType,
                backend = GuestBackendKind.EXTERNAL_VM,
                performanceLabel = "Emulated (bring ISO)",
                note = "Full SteamOS recovery ISOs expect x86_64 + AMD GPU. Bring your own ISO for VM testing; " +
                    "for games, prefer SteamOS / Steam (Proton + FEX/Box64).",
            )
        }
    }
}

val ROMImage.parsedOsType: GuestOsType get() = GuestOsType.fromId(osType)
val ROMImage.parsedImageFormat: ImageFormat get() = ImageFormat.fromId(imageFormat)
val ROMImage.isMultiOsProfile: Boolean get() = parsedOsType != GuestOsType.ANDROID

val ROMImage.badgeCode: String
    get() = when (parsedOsType) {
        GuestOsType.ANDROID -> apiLevel.toString()
        GuestOsType.ANDROID_LEGACY -> "4.x"
        GuestOsType.WINDOWS_APP, GuestOsType.WINDOWS_OS -> "WIN"
        GuestOsType.STEAMOS_CLIENT, GuestOsType.STEAMOS_OS -> "STM"
    }

/** Built-in profiles and filename heuristics so Android 4, Windows, and SteamOS are first-class without bundling copyrighted ROMs. */
object GuestProfiles {
    val builtIn: List<ROMImage> = listOf(
        ROMImage(
            id = "profile-android-4-arm32",
            displayName = "Android 4.4.2 KitKat (ARMv7a, Fast)",
            androidVersion = "4.4.2",
            apiLevel = 19,
            description = "Official Google AOSP KitKat armeabi-v7a system image (152 MB). " +
                "Primary BanyanOS target: runs via Banyan Engine + Dynarmic ARM32->ARM64 JIT.",
            downloadUrl = "https://dl.google.com/android/repository/sys-img/android/armeabi-v7a-19_r05.zip",
            sha256 = "",
            sizeBytes = 159_871_567L,
            supportedAbis = listOf(AbiCompat.ARMEABI_V7A),
            abiNative = listOf(AbiCompat.ARMEABI_V7A),
            bridgeIsas = emptyList(),
            has32BitSupport = true,
            releaseDate = "Official Google SDK image",
            engines = listOf("banyan"),
            isLocal = false,
            isDownloaded = false,
            downloadState = ROMDownloadState.NOT_DOWNLOADED,
            osType = GuestOsType.ANDROID_LEGACY.id,
            imageFormat = ImageFormat.DISK_IMAGE.id,
            requiresUserImage = false,
            sourceUrl = "https://dl.google.com/android/repository/sys-img/android/sys-img2-3.xml",
        ),
        ROMImage(
            id = "profile-android-5-arm64",
            displayName = "Android 5.1.1 Lollipop (ARM64 Native)",
            androidVersion = "5.1.1",
            apiLevel = 22,
            description = "Official Google AOSP Lollipop arm64-v8a system image (209 MB). " +
                "Auto-routes to Banyan Native ARM64 seccomp backend (zero JIT overhead).",
            downloadUrl = "https://dl.google.com/android/repository/sys-img/android/arm64-v8a-22_r02.zip",
            sha256 = "",
            sizeBytes = 219_124_634L,
            supportedAbis = listOf(AbiCompat.ARM64_V8A),
            abiNative = listOf(AbiCompat.ARM64_V8A),
            bridgeIsas = emptyList(),
            has32BitSupport = false,
            releaseDate = "Official Google SDK image",
            engines = listOf("banyan"),
            isLocal = false,
            isDownloaded = false,
            downloadState = ROMDownloadState.NOT_DOWNLOADED,
            osType = GuestOsType.ANDROID.id,
            imageFormat = ImageFormat.DISK_IMAGE.id,
            requiresUserImage = false,
            sourceUrl = "https://dl.google.com/android/repository/sys-img/android/sys-img2-3.xml",
        ),
    )

    fun inferOsTypeFromFileName(fileName: String, format: ImageFormat): GuestOsType {
        val lower = fileName.lowercase()
        return when (format) {
            ImageFormat.VROM -> GuestOsType.ANDROID
            ImageFormat.ROOTFS_TAR -> if ("steam" in lower || "holo" in lower || "bazzite" in lower) {
                GuestOsType.STEAMOS_CLIENT
            } else {
                GuestOsType.WINDOWS_APP
            }
            ImageFormat.ISO, ImageFormat.DISK_IMAGE -> when {
                "steam" in lower || "holo" in lower || "bazzite" in lower -> GuestOsType.STEAMOS_OS
                "android" in lower || "lineage" in lower || "cm-" in lower || "kitkat" in lower || "jelly" in lower -> {
                    if ("4." in lower || "kitkat" in lower || "jelly" in lower || "ics" in lower) {
                        GuestOsType.ANDROID_LEGACY
                    } else {
                        GuestOsType.ANDROID
                    }
                }
                else -> GuestOsType.WINDOWS_OS
            }
        }
    }
}
