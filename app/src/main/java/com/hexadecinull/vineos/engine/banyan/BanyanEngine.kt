package com.hexadecinull.vineos.engine.banyan

import android.app.ActivityManager
import android.content.Context
import android.os.Build
import com.hexadecinull.vineos.engine.userland.UserlandProbeRunner
import com.hexadecinull.vineos.native.VineRuntime
import com.hexadecinull.vineos.util.GpuSupport
import dagger.hilt.android.qualifiers.ApplicationContext
import java.io.File
import javax.inject.Inject
import javax.inject.Singleton

data class BanyanDeviceSummary(
    val primaryAbi: String,
    val abis: List<String>,
    val supports32BitHardware: Boolean,
    val ramMb: Long,
    val cpuCount: Int,
    val bigCores: Int,
    val gpuName: String,
    val gpuTier: String,
    val hasSeccompProbe: Boolean,
    val hasElfLoader: Boolean,
    val hasProot: Boolean,
    val hasLegacyQemu: Boolean,
    val tilesBytesUsed: Long,
)

/**
 * Banyan Engine — the single unified rootless engine for BanyanOS.
 * Requires zero root, zero Shizuku, zero AVF, and zero /dev/kvm.
 */
@Singleton
class BanyanEngine @Inject constructor(
    @ApplicationContext private val context: Context,
    val tileManager: TileManager,
    val userlandProbe: UserlandProbeRunner,
) {
    private val nativeDir = File(context.applicationInfo.nativeLibraryDir)

    fun summary(): BanyanDeviceSummary {
        val am = context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
        val info = ActivityManager.MemoryInfo()
        am?.getMemoryInfo(info)
        val ramMb = (info.totalMem / (1024L * 1024L)).coerceAtLeast(0L)
        val gpu = runCatching { GpuSupport.detect(context).vulkanDevice }.getOrDefault("")
        val abis = Build.SUPPORTED_ABIS.toList()
        val has32Bit = if (VineRuntime.isLoaded) VineRuntime.hostSupportsAArch32() else Build.SUPPORTED_32_BIT_ABIS.isNotEmpty()
        return BanyanDeviceSummary(
            primaryAbi = abis.firstOrNull().orEmpty(),
            abis = abis,
            supports32BitHardware = has32Bit,
            ramMb = ramMb,
            cpuCount = Runtime.getRuntime().availableProcessors().coerceAtLeast(1),
            bigCores = BanyanSession.bigCoreCount(),
            gpuName = gpu.ifBlank { "Software fallback" },
            gpuTier = BanyanSession.selectGpuTier(gpu),
            hasSeccompProbe = File(nativeDir, "libvine_uprobe.so").exists(),
            hasElfLoader = File(nativeDir, "libvine_urun.so").exists(),
            hasProot = File(nativeDir, "libproot.so").exists(),
            hasLegacyQemu = File(nativeDir, "libqemu_system_i386.so").exists(),
            tilesBytesUsed = tileManager.totalBytesUsed(),
        )
    }

    fun diagnosticReport(): String {
        val s = summary()
        val probe = userlandProbe.lastState()
        return buildString {
            appendLine("BanyanOS — Banyan Engine (single rootless engine)")
            appendLine("Device: ${Build.MANUFACTURER} ${Build.MODEL} (Android ${Build.VERSION.RELEASE}, API ${Build.VERSION.SDK_INT})")
            appendLine("ABI: ${s.primaryAbi} (all: ${s.abis.joinToString(", ")}, 32-bit HW: ${s.supports32BitHardware})")
            appendLine("CPU: ${s.cpuCount} cores (${s.bigCores} performance cores), RAM: ${s.ramMb} MB")
            appendLine("GPU: ${s.gpuName} -> tier=${s.gpuTier}")
            appendLine("Core binaries:")
            appendLine("  libvine_uprobe.so: ${s.hasSeccompProbe}")
            appendLine("  libvine_urun.so: ${s.hasElfLoader}")
            appendLine("  libproot.so: ${s.hasProot}")
            appendLine("  libqemu_system_i386.so (optional legacy ISO): ${s.hasLegacyQemu}")
            appendLine("Seccomp gate probe: ${probe ?: "not run yet"}")
            appendLine("Installed tiles: ${s.tilesBytesUsed / (1024L * 1024L)} MB")
        }
    }

    companion object {
        const val ENGINE_NAME = "Banyan Engine"
        const val APP_NAME = "BanyanOS"
    }
}
