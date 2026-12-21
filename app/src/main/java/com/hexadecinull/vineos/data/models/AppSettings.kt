package com.hexadecinull.vineos.data.models

/** Every app wide setting with its default. Stored by AppPreferences. New settings need a default here so older installs keep working. */
data class AppSettings(
    val themeMode: ThemeMode = ThemeMode.SYSTEM,
    val amoled: Boolean = false,
    val dynamicColor: Boolean = false,
    val accent: AccentColor = AccentColor.VINE,
    val animations: AnimationLevel = AnimationLevel.FULL,
    val language: String = LANGUAGE_SYSTEM,
    val haptics: Boolean = true,
    val keepScreenOn: Boolean = true,
    val defaultRamMb: Int = 1024,
    val defaultStorageMb: Int = 4096,
    val defaultCpuCores: Int = 0,
    val defaultGpu: GpuBackend = GpuBackend.AUTO,
    val defaultPerf: PerfProfile = PerfProfile.BALANCED,
    val defaultFpsCap: Int = 0,
    val ashmemShim: Boolean = true,
    val navButtons: NavButtonsMode = NavButtonsMode.BOTTOM_BAR,
    val screenFit: ScreenFit = ScreenFit.FILL,
    val guestResolution: GuestResolution = GuestResolution.BALANCED,
    val avoidCutout: Boolean = false,
    val guestNetwork: Boolean = true,
    val allowRootInstances: Boolean = false,
    val showTechnicalInfo: Boolean = false,
    val engineMode: EngineMode = EngineMode.AUTO,
    val privilegeMode: PrivilegeMode = PrivilegeMode.AUTO,
    val customShizukuPackages: String = "",
    val keepAlive: Boolean = false,
    val idleShutdownSeconds: Int = 60,
    val logLevel: LogLevel = LogLevel.INFO,
    val logToFile: Boolean = false,
    val onboardingDone: Boolean = false,
    val showDisplayStats: Boolean = false,
    val hvBackend: HvBackend = HvBackend.AUTO,
    val hvExtraArgs: String = "",
    val shutdownGraceSeconds: Int = 25,
    val defaultZramMb: Int = 0,
    val developerUnlocked: Boolean = false,
    val onboardingVersion: Int = 0,
    val whatsNewSeenCode: Int = 0,
    val logBufferLines: Int = 6000,
    val logTimestamps: Boolean = true,
    val logWrapLines: Boolean = true,
    val terminalFontSp: Int = 12,
) {
    companion object {
        const val LANGUAGE_SYSTEM = "system"

        // Only languages with a values-xx/strings.xml and a locales_config.xml entry, LocaleHelperTest keeps the three in step
        val LANGUAGES = listOf(
            "en", "fr", "es", "zh", "ru", "de", "pl", "hu",
            "pt", "ar", "nl", "it", "ja", "ko", "tr", "id",
            "ro", "sv", "da", "nb", "fi", "hi", "vi", "bn",
            "th", "uk", "sq", "sr", "et", "lt", "lv",
        )
    }
}

/** Settings that only exist in debug builds. */
data class DebugSettings(
    val skipSpoof: Boolean = false,
    val forceShizukuProbeOnStart: Boolean = false,
    val helperCommandTimeoutScale: Int = 1,
    val bootTimeoutSeconds: Int = 120,
    val logHelperTraffic: Boolean = false,
    val verboseLogging: Boolean = false,
    val simulateHelperFailure: Boolean = false,
    val simulateSlowBoot: Boolean = false,
    val disableForegroundService: Boolean = false,
    val extraGuestProps: String = "",
    val forcePresenter: Int = -1,
    val simulateRootDenied: Boolean = false,
    val disableGuestAgent: Boolean = false,
    val traceDisplayLink: Boolean = false,
    val hvForceBackend: Int = -1,
    val hvSkipCapabilityGate: Boolean = false,
    val hvCrosvmPath: String = "",
    val hvExtraCmdline: String = "",
    val hiddenApiMode: Int = 0,
    val simulateNoHypervisor: Boolean = false,
    val simulateAvfBlocked: Boolean = false,
    val logGuestConsole: Boolean = true,
    val logLinkTraffic: Boolean = false,
    val logHostCommands: Boolean = false,
    val retainRunDirs: Boolean = false,
    val strictMode: Boolean = false,
)
