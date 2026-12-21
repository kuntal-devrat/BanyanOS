package com.hexadecinull.vineos.data.models

import androidx.annotation.StringRes
import com.hexadecinull.vineos.R

/** Light, dark, or follow the system. */
enum class ThemeMode(@StringRes val labelRes: Int) {
    SYSTEM(R.string.theme_mode_system),
    LIGHT(R.string.theme_mode_light),
    DARK(R.string.theme_mode_dark),
    ;

    fun isDark(systemDark: Boolean): Boolean = when (this) {
        SYSTEM -> systemDark
        LIGHT -> false
        DARK -> true
    }

    companion object {
        fun fromName(name: String?): ThemeMode = entries.firstOrNull { it.name == name } ?: SYSTEM
    }
}

/** The accent the whole palette is built from. [hue] is in degrees on the colour wheel. */
enum class AccentColor(@StringRes val labelRes: Int, val hue: Float) {
    VINE(R.string.accent_vine, 92f),
    OCEAN(R.string.accent_ocean, 212f),
    TEAL(R.string.accent_teal, 176f),
    VIOLET(R.string.accent_violet, 268f),
    ROSE(R.string.accent_rose, 340f),
    SUNSET(R.string.accent_sunset, 22f),
    GOLD(R.string.accent_gold, 46f),
    ;

    companion object {
        fun fromName(name: String?): AccentColor = entries.firstOrNull { it.name == name } ?: VINE
    }
}

/** How much the UI animates. [scale] multiplies every duration, 0 means no animation at all. */
enum class AnimationLevel(@StringRes val labelRes: Int, @StringRes val descRes: Int, val scale: Float) {
    FULL(R.string.anim_full, R.string.anim_full_desc, 1f),
    REDUCED(R.string.anim_reduced, R.string.anim_reduced_desc, 0.5f),
    OFF(R.string.anim_off, R.string.anim_off_desc, 0f),
    ;

    companion object {
        fun fromName(name: String?): AnimationLevel = entries.firstOrNull { it.name == name } ?: FULL
    }
}

/** How the guest draws and how the host shows it. [wire] goes to the guest, [presenter] picks the native presenter, which falls back by itself. */
enum class GpuBackend(@StringRes val labelRes: Int, @StringRes val descRes: Int, val wire: String) {
    AUTO(R.string.gpu_auto, R.string.gpu_auto_desc, "auto"),
    GLES(R.string.gpu_gles, R.string.gpu_gles_desc, "gles"),
    VULKAN(R.string.gpu_vulkan, R.string.gpu_vulkan_desc, "vulkan"),
    SOFTWARE(R.string.gpu_software, R.string.gpu_software_desc, "software"),
    ;

    /** Presenter number for the native display bridge: 0 software, 1 OpenGL ES, 2 Vulkan. Automatic takes Vulkan when the probe passed. */
    fun presenter(vulkanUsable: Boolean): Int = when (this) {
        SOFTWARE -> HOST_SOFTWARE
        VULKAN -> HOST_VULKAN
        GLES -> HOST_GLES
        AUTO -> if (vulkanUsable) HOST_VULKAN else HOST_GLES
    }

    companion object {
        const val HOST_SOFTWARE = 0
        const val HOST_GLES = 1
        const val HOST_VULKAN = 2

        fun fromName(name: String?): GpuBackend = entries.firstOrNull { it.name == name } ?: AUTO
    }
}

/** CPU and memory trade off for the guest. [wire] is the value the guest receives. */
enum class PerfProfile(@StringRes val labelRes: Int, @StringRes val descRes: Int, val wire: String) {
    BATTERY(R.string.perf_battery, R.string.perf_battery_desc, "battery"),
    BALANCED(R.string.perf_balanced, R.string.perf_balanced_desc, "balanced"),
    PERFORMANCE(R.string.perf_performance, R.string.perf_performance_desc, "performance"),
    ;

    companion object {
        fun fromName(name: String?): PerfProfile = entries.firstOrNull { it.name == name } ?: BALANCED
    }
}

/** Which engine boots a ROM: container (root), hypervisor (AVF/crosvm), rootless (default fallback), or automatic. */
enum class EngineMode(@StringRes val labelRes: Int, @StringRes val descRes: Int) {
    AUTO(R.string.engine_auto, R.string.engine_auto_desc),
    ROOTLESS(R.string.engine_rootless, R.string.engine_rootless_desc),
    CONTAINER(R.string.engine_container, R.string.engine_container_desc),
    HYPERVISOR(R.string.engine_hv, R.string.engine_hv_desc),
    ;

    companion object {
        fun fromName(name: String?): EngineMode = when (name) {
            "VM" -> HYPERVISOR
            else -> entries.firstOrNull { it.name == name } ?: AUTO
        }
    }
}

/** Which launcher the hypervisor engine uses: Android's own virtualization service, or crosvm started by VineOS as root. */
enum class HvBackend(@StringRes val labelRes: Int, @StringRes val descRes: Int) {
    AUTO(R.string.hv_backend_auto, R.string.hv_backend_auto_desc),
    AVF(R.string.hv_backend_avf, R.string.hv_backend_avf_desc),
    CROSVM(R.string.hv_backend_crosvm, R.string.hv_backend_crosvm_desc),
    ;

    companion object {
        fun fromName(name: String?): HvBackend = entries.firstOrNull { it.name == name } ?: AUTO
    }
}

/** Which way the engine gets privileged access: automatic, root only, or Shizuku only. */
enum class PrivilegeMode(@StringRes val labelRes: Int, @StringRes val descRes: Int) {
    AUTO(R.string.priv_auto, R.string.priv_auto_desc),
    ROOT(R.string.priv_root, R.string.priv_root_desc),
    SHIZUKU(R.string.priv_shizuku, R.string.priv_shizuku_desc),
    ;

    companion object {
        fun fromName(name: String?): PrivilegeMode = entries.firstOrNull { it.name == name } ?: AUTO
    }
}

/** Log severities. [priority] orders them, [tag] is the one letter shown in the log. */
enum class LogLevel(val priority: Int, val tag: Char) {
    VERBOSE(0, 'V'),
    DEBUG(1, 'D'),
    INFO(2, 'I'),
    WARN(3, 'W'),
    ERROR(4, 'E'),
    ;

    companion object {
        fun fromName(name: String?): LogLevel = entries.firstOrNull { it.name == name } ?: INFO
    }
}
