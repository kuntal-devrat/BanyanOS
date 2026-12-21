package com.hexadecinull.vineos.data.models

import androidx.room.Entity
import androidx.room.PrimaryKey
import java.util.UUID
import kotlinx.serialization.Serializable

/** One virtual device: its identity, the ROM it was made from, where its files live and its last known status. */
@Entity(tableName = "vm_instances")
data class VMInstance(
    @PrimaryKey val id: String = UUID.randomUUID().toString(),
    val name: String,
    val romId: String,
    val romVersion: String,
    val storagePath: String,
    val status: VMStatus = VMStatus.STOPPED,
    val createdAt: Long = System.currentTimeMillis(),
    val lastUsedAt: Long = System.currentTimeMillis(),
    val ramMb: Int = 1024,
    val cpuCores: Int = 0,
    val storageMb: Int = 4096,
    val androidVersionDisplay: String,
    val isRooted: Boolean = false,
    val iconEmoji: String = "🟢",
    val settingsJson: String = "",
)

/** Decodes the per instance settings. */
fun VMInstance.settings(): InstanceSettings = InstanceSettings.decode(settingsJson)

/** Lifecycle of an instance. Only STOPPED survives a restart of the app, see InstanceRepository.resetAllStatuses. */
enum class VMStatus {
    STOPPED,
    BOOTING,
    RUNNING,
    PAUSED,
    ERROR,
}

/** A ROM from the online list or imported from storage. [supportedAbis] lists every ABI it claims, [abiNative] and [bridgeIsas] say how. */
@Serializable
data class ROMImage(
    val id: String,
    val displayName: String,
    val androidVersion: String,
    val apiLevel: Int,
    val description: String,
    val downloadUrl: String,
    val sha256: String,
    val sizeBytes: Long,
    val minHostApiLevel: Int = 26,
    val supportedAbis: List<String>,
    val has32BitSupport: Boolean,
    val releaseDate: String,
    val engines: List<String> = listOf("container"),
    val isLocal: Boolean = false,
    val localPath: String? = null,
    val isDownloaded: Boolean = false,
    val downloadState: ROMDownloadState = ROMDownloadState.NOT_DOWNLOADED,
    val abiNative: List<String> = emptyList(),
    val bridgeIsas: List<String> = emptyList(),
    val osType: String = "android",
    val imageFormat: String = "vrom",
    val requiresUserImage: Boolean = false,
    val sourceUrl: String = "",
)

/** Where a ROM is on its way from the server to the phone. */
enum class ROMDownloadState {
    NOT_DOWNLOADED,
    DOWNLOADING,
    VERIFYING,
    READY,
    CORRUPTED,
}

/** True when the ROM carries a hypervisor profile, which can run without root through the Android virtualization framework. */
val ROMImage.runsWithoutRoot: Boolean get() = "hv" in engines

/** Bytes received so far, with [progressFraction] clamped to 0..1. */
data class DownloadProgress(val romId: String, val bytesDownloaded: Long, val totalBytes: Long, val state: ROMDownloadState) {
    val progressFraction: Float
        get() = if (totalBytes > 0) (bytesDownloaded.toFloat() / totalBytes.toFloat()).coerceIn(0f, 1f) else 0f
    val progressPercent: Int
        get() = (progressFraction * 100).toInt()
}
