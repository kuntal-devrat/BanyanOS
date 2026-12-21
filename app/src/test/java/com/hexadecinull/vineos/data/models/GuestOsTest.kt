package com.hexadecinull.vineos.data.models

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class GuestOsTest {
    @Test
    fun `GuestOsType maps each OS to the recommended backend`() {
        assertThat(GuestOsType.ANDROID.defaultBackend).isEqualTo(GuestBackendKind.HYPERVISOR_OR_CONTAINER)
        assertThat(GuestOsType.ANDROID_LEGACY.defaultBackend).isEqualTo(GuestBackendKind.TRANSLATION_LAYER)
        assertThat(GuestOsType.WINDOWS_APP.defaultBackend).isEqualTo(GuestBackendKind.TRANSLATION_LAYER)
        assertThat(GuestOsType.WINDOWS_OS.defaultBackend).isEqualTo(GuestBackendKind.EXTERNAL_VM)
        assertThat(GuestOsType.STEAMOS_CLIENT.defaultBackend).isEqualTo(GuestBackendKind.TRANSLATION_LAYER)
        assertThat(GuestOsType.STEAMOS_OS.defaultBackend).isEqualTo(GuestBackendKind.EXTERNAL_VM)
    }

    @Test
    fun `ImageFormat detects vrom, iso, disk images, and rootfs archives`() {
        assertThat(ImageFormat.fromFileName("vine.vrom")).isEqualTo(ImageFormat.VROM)
        assertThat(ImageFormat.fromFileName("android-x86-4.4-r5.ISO")).isEqualTo(ImageFormat.ISO)
        assertThat(ImageFormat.fromFileName("win11.qcow2")).isEqualTo(ImageFormat.DISK_IMAGE)
        assertThat(ImageFormat.fromFileName("debian-arm64.tar.gz")).isEqualTo(ImageFormat.ROOTFS_TAR)
        assertThat(ImageFormat.fromFileName("notes.md")).isNull()
    }

    @Test
    fun `GuestProfiles builtIn focuses on Android 4 ARMv7a without x86 ROMs`() {
        val profiles = GuestProfiles.builtIn
        assertThat(profiles.map { it.id }).containsExactly("profile-android-4-arm32")
        assertThat(profiles.first().parsedOsType).isEqualTo(GuestOsType.ANDROID_LEGACY)
        assertThat(profiles.first().supportedAbis).containsExactly(AbiCompat.ARMEABI_V7A)
    }

    @Test
    fun `GuestProfiles infers OS from imported filenames`() {
        assertThat(GuestProfiles.inferOsTypeFromFileName("android-x86-4.4-r5.iso", ImageFormat.ISO))
            .isEqualTo(GuestOsType.ANDROID_LEGACY)
        assertThat(GuestProfiles.inferOsTypeFromFileName("steamos-recovery.iso", ImageFormat.ISO))
            .isEqualTo(GuestOsType.STEAMOS_OS)
        assertThat(GuestProfiles.inferOsTypeFromFileName("win10.iso", ImageFormat.ISO))
            .isEqualTo(GuestOsType.WINDOWS_OS)
        assertThat(GuestProfiles.inferOsTypeFromFileName("steam-rootfs.tar.xz", ImageFormat.ROOTFS_TAR))
            .isEqualTo(GuestOsType.STEAMOS_CLIENT)
        assertThat(GuestProfiles.inferOsTypeFromFileName("wine-debian-arm64.tar.gz", ImageFormat.ROOTFS_TAR))
            .isEqualTo(GuestOsType.WINDOWS_APP)
    }

    @Test
    fun `GuestOsPlanner recommends translation layer for games on arm64`() {
        val win = GuestOsPlanner.recommend(GuestOsType.WINDOWS_APP, AbiCompat.ARM64_V8A)
        assertThat(win.backend).isEqualTo(GuestBackendKind.TRANSLATION_LAYER)
        assertThat(win.performanceLabel).contains("JIT")

        val steam = GuestOsPlanner.recommend(GuestOsType.STEAMOS_CLIENT, AbiCompat.ARM64_V8A)
        assertThat(steam.backend).isEqualTo(GuestBackendKind.TRANSLATION_LAYER)
        assertThat(steam.performanceLabel).contains("JIT")
    }

    @Test
    fun `InstanceSettings round-trips multi-OS fields with no DB migration`() {
        val original = InstanceSettings(
            osType = GuestOsType.STEAMOS_CLIENT.id,
            guestBackend = GuestBackendKind.TRANSLATION_LAYER.id,
            imageFormat = ImageFormat.ROOTFS_TAR.id,
        )
        val decoded = InstanceSettings.decode(original.encode())
        assertThat(decoded.osType).isEqualTo("steamos_client")
        assertThat(decoded.guestBackend).isEqualTo("translation_layer")
        assertThat(decoded.imageFormat).isEqualTo("rootfs_tar")
    }
}
