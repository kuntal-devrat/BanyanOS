package com.hexadecinull.vineos.util

import android.app.ActivityManager
import android.content.Context
import android.content.pm.PackageManager
import com.hexadecinull.vineos.data.models.GpuBackend
import com.hexadecinull.vineos.native.VineRuntime

/** What graphics options this device offers, found once and remembered. */
object GpuSupport {
    /** [vulkan] is declared by the system, [vulkanUsable] means the native probe found a GPU that can present to a window. */
    data class Info(
        val vulkan: Boolean,
        val vulkanVersion: String,
        val gles: String,
        val vulkanUsable: Boolean = false,
        val vulkanDevice: String = "",
        val vulkanNote: String = "",
    ) {
        /** Vulkan is only offered when the probe worked, everything else is always available. */
        fun supports(backend: GpuBackend): Boolean = backend != GpuBackend.VULKAN || vulkanUsable
    }

    /** Parsed answer of the native Vulkan probe. */
    data class VulkanProbe(val usable: Boolean, val version: String, val device: String, val note: String)

    @Volatile
    private var cached: Info? = null

    /** The first call probes and every later call returns the same result, so it is cheap to call from composables. */
    fun detect(context: Context): Info = cached ?: probe(context).also { cached = it }

    private fun probe(context: Context): Info {
        val pm = context.packageManager
        val feature = pm.systemAvailableFeatures.firstOrNull { it.name == PackageManager.FEATURE_VULKAN_HARDWARE_VERSION }
        val declaredVersion = feature?.let { f ->
            val v = f.version
            "${v shr 22}.${(v shr 12) and 0x3ff}"
        }.orEmpty()
        val am = context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
        val gles = am.deviceConfigurationInfo.glEsVersion.orEmpty()

        // The feature flag only says the hardware can do Vulkan, the probe checks that the loader and a presentable GPU exist
        val probe = if (feature != null && VineRuntime.isLoaded) {
            runCatching { parseVulkanProbe(VineRuntime.probeVulkan()) }.getOrNull()
        } else {
            null
        }
        return Info(
            vulkan = feature != null,
            vulkanVersion = probe?.version?.takeIf { it.isNotEmpty() } ?: declaredVersion,
            gles = gles,
            vulkanUsable = probe?.usable == true,
            vulkanDevice = probe?.device.orEmpty(),
            vulkanNote = probe?.note.orEmpty(),
        )
    }

    /** Parses the "usable|apiVersion|gpuName|note" line from the native probe. Anything malformed counts as unusable. */
    fun parseVulkanProbe(raw: String): VulkanProbe {
        val parts = raw.split('|', limit = 4)
        if (parts.size < 4) return VulkanProbe(usable = false, version = "", device = "", note = "unreadable probe result")
        return VulkanProbe(usable = parts[0] == "1", version = parts[1], device = parts[2], note = parts[3])
    }
}
