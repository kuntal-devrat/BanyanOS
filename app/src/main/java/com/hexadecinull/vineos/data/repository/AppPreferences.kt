package com.hexadecinull.vineos.data.repository

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.MutablePreferences
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.emptyPreferences
import androidx.datastore.preferences.core.intPreferencesKey
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import com.hexadecinull.vineos.data.models.AccentColor
import com.hexadecinull.vineos.data.models.AnimationLevel
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.data.models.DebugSettings
import com.hexadecinull.vineos.data.models.EngineMode
import com.hexadecinull.vineos.data.models.GpuBackend
import com.hexadecinull.vineos.data.models.GuestResolution
import com.hexadecinull.vineos.data.models.HvBackend
import com.hexadecinull.vineos.data.models.LogLevel
import com.hexadecinull.vineos.data.models.NavButtonsMode
import com.hexadecinull.vineos.data.models.PerfProfile
import com.hexadecinull.vineos.data.models.PrivilegeMode
import com.hexadecinull.vineos.data.models.ScreenFit
import com.hexadecinull.vineos.data.models.ThemeMode
import com.hexadecinull.vineos.util.LocaleHelper
import dagger.hilt.android.qualifiers.ApplicationContext
import java.io.IOException
import javax.inject.Inject
import javax.inject.Singleton
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.catch
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map

private val Context.dataStore: DataStore<Preferences> by preferencesDataStore(name = "vineos_prefs")

/** App wide settings in DataStore. The UI reads [settings] as one flow and changes it through [update]. */
@Singleton
class AppPreferences @Inject constructor(@ApplicationContext private val context: Context) {
    private val store = context.dataStore

    /** The DataStore keys. Renaming one resets that setting for existing users, so change them only with a migration. */
    private object K {
        val THEME_MODE = stringPreferencesKey("theme_mode")
        val AMOLED = booleanPreferencesKey("amoled")
        val DYNAMIC_COLOR = booleanPreferencesKey("dynamic_color_v2")
        val ACCENT = stringPreferencesKey("accent")
        val ANIMATIONS = stringPreferencesKey("animations")
        val LANGUAGE = stringPreferencesKey("language")
        val HAPTICS = booleanPreferencesKey("haptics")
        val KEEP_SCREEN_ON = booleanPreferencesKey("keep_screen_on")
        val RAM = intPreferencesKey("default_ram_mb")
        val STORAGE = intPreferencesKey("default_storage_mb")
        val CPU = intPreferencesKey("default_cpu_cores")
        val GPU = stringPreferencesKey("default_gpu")
        val PERF = stringPreferencesKey("default_perf")
        val FPS = intPreferencesKey("default_fps_cap")
        val ASHMEM = booleanPreferencesKey("ashmem_shim")
        val NAV_BUTTONS = stringPreferencesKey("nav_buttons_mode")
        val SCREEN_FIT = stringPreferencesKey("screen_fit")
        val GUEST_RESOLUTION = stringPreferencesKey("guest_resolution")
        val AVOID_CUTOUT = booleanPreferencesKey("avoid_cutout")
        val GUEST_NETWORK = booleanPreferencesKey("guest_network")
        val ALLOW_ROOT = booleanPreferencesKey("allow_root_instances")
        val TECH_INFO = booleanPreferencesKey("show_tech_info")
        val ENGINE = stringPreferencesKey("engine_mode")
        val PRIVILEGE = stringPreferencesKey("privilege_mode")
        val SHIZUKU_PACKAGES = stringPreferencesKey("shizuku_packages")
        val KEEP_ALIVE = booleanPreferencesKey("keep_alive")
        val IDLE_SHUTDOWN = intPreferencesKey("idle_shutdown_s")
        val LOG_LEVEL = stringPreferencesKey("log_level")
        val LOG_TO_FILE = booleanPreferencesKey("log_to_file")
        val ONBOARDING = booleanPreferencesKey("onboarding_done")
        val DISPLAY_STATS = booleanPreferencesKey("display_stats")
        val HV_BACKEND = stringPreferencesKey("hv_backend")
        val HV_EXTRA_ARGS = stringPreferencesKey("hv_extra_args")
        val SHUTDOWN_GRACE = intPreferencesKey("shutdown_grace_s")
        val ZRAM = intPreferencesKey("default_zram_mb")
        val DEV_UNLOCKED = booleanPreferencesKey("developer_unlocked")
        val ONBOARDING_VERSION = intPreferencesKey("onboarding_version")
        val WHATS_NEW_SEEN = intPreferencesKey("whats_new_seen_code")
        val LOG_BUFFER = intPreferencesKey("log_buffer_lines")
        val LOG_TIMESTAMPS = booleanPreferencesKey("log_timestamps")
        val LOG_WRAP = booleanPreferencesKey("log_wrap_lines")
        val TERMINAL_FONT = intPreferencesKey("terminal_font_sp")

        val D_VERBOSE = booleanPreferencesKey("dbg_verbose")
        val D_SKIP_SPOOF = booleanPreferencesKey("dbg_skip_spoof")
        val D_PROBE_ON_START = booleanPreferencesKey("dbg_probe_on_start")
        val D_TIMEOUT_SCALE = intPreferencesKey("dbg_timeout_scale")
        val D_BOOT_TIMEOUT = intPreferencesKey("dbg_boot_timeout")
        val D_HELPER_TRAFFIC = booleanPreferencesKey("dbg_helper_traffic")
        val D_SIM_FAIL = booleanPreferencesKey("dbg_sim_fail")
        val D_SIM_SLOW = booleanPreferencesKey("dbg_sim_slow")
        val D_NO_FGS = booleanPreferencesKey("dbg_no_fgs")
        val D_EXTRA_PROPS = stringPreferencesKey("dbg_extra_props")
        val D_FORCE_PRESENTER = intPreferencesKey("dbg_force_presenter")
        val D_SIM_ROOT_DENIED = booleanPreferencesKey("dbg_sim_root_denied")
        val D_NO_AGENT = booleanPreferencesKey("dbg_no_agent")
        val D_TRACE_DISPLAY = booleanPreferencesKey("dbg_trace_display")
        val D_HV_BACKEND = intPreferencesKey("dbg_hv_backend")
        val D_HV_SKIP_GATE = booleanPreferencesKey("dbg_hv_skip_gate")
        val D_HV_CROSVM_PATH = stringPreferencesKey("dbg_hv_crosvm_path")
        val D_HV_CMDLINE = stringPreferencesKey("dbg_hv_cmdline")
        val D_HIDDEN_API = intPreferencesKey("dbg_hidden_api")
        val D_SIM_NO_HV = booleanPreferencesKey("dbg_sim_no_hv")
        val D_SIM_AVF_BLOCKED = booleanPreferencesKey("dbg_sim_avf_blocked")
        val D_LOG_CONSOLE = booleanPreferencesKey("dbg_log_console")
        val D_LOG_LINK = booleanPreferencesKey("dbg_log_link")
        val D_LOG_HOST_CMD = booleanPreferencesKey("dbg_log_host_cmd")
        val D_RETAIN_RUN = booleanPreferencesKey("dbg_retain_run")
        val D_STRICT = booleanPreferencesKey("dbg_strict_mode")
    }

    private val prefsFlow: Flow<Preferences> = store.data.catch { e ->
        if (e is IOException) emit(emptyPreferences()) else throw e
    }

    val settings: Flow<AppSettings> = prefsFlow.map { it.toSettings() }.distinctUntilChanged()

    val debugSettings: Flow<DebugSettings> = prefsFlow.map { it.toDebug() }.distinctUntilChanged()

    val defaultRamMb: Flow<Int> = settings.map { it.defaultRamMb }.distinctUntilChanged()
    val defaultStorageMb: Flow<Int> = settings.map { it.defaultStorageMb }.distinctUntilChanged()
    val defaultCpuCores: Flow<Int> = settings.map { it.defaultCpuCores }.distinctUntilChanged()
    val allowRootInstances: Flow<Boolean> = settings.map { it.allowRootInstances }.distinctUntilChanged()
    val screenFit: Flow<ScreenFit> = settings.map { it.screenFit }.distinctUntilChanged()
    val guestResolution: Flow<GuestResolution> = settings.map { it.guestResolution }.distinctUntilChanged()
    val guestNetwork: Flow<Boolean> = settings.map { it.guestNetwork }.distinctUntilChanged()
    val navButtons: Flow<NavButtonsMode> = settings.map { it.navButtons }.distinctUntilChanged()
    val avoidCutout: Flow<Boolean> = settings.map { it.avoidCutout }.distinctUntilChanged()

    /** Applies [transform] to the current settings in one transaction. A language change is also copied to SharedPreferences, since the locale is needed first. */
    suspend fun update(transform: (AppSettings) -> AppSettings) {
        var language: String? = null
        store.edit { p ->
            val before = p.toSettings()
            val after = transform(before)
            p.write(after)
            if (after.language != before.language) language = after.language
        }
        language?.let { LocaleHelper.write(context, it) }
    }

    /** Same as [update], for the debug only settings. */
    suspend fun updateDebug(transform: (DebugSettings) -> DebugSettings) {
        store.edit { p -> p.writeDebug(transform(p.toDebug())) }
    }

    private fun Preferences.toSettings() = AppSettings(
        themeMode = ThemeMode.fromName(this[K.THEME_MODE]),
        amoled = this[K.AMOLED] ?: false,
        dynamicColor = this[K.DYNAMIC_COLOR] ?: false,
        accent = AccentColor.fromName(this[K.ACCENT]),
        animations = AnimationLevel.fromName(this[K.ANIMATIONS]),
        language = this[K.LANGUAGE] ?: AppSettings.LANGUAGE_SYSTEM,
        haptics = this[K.HAPTICS] ?: true,
        keepScreenOn = this[K.KEEP_SCREEN_ON] ?: true,
        defaultRamMb = this[K.RAM] ?: DEFAULT_RAM_MB,
        defaultStorageMb = this[K.STORAGE] ?: DEFAULT_STORAGE_MB,
        defaultCpuCores = this[K.CPU] ?: DEFAULT_CPU_CORES,
        defaultGpu = GpuBackend.fromName(this[K.GPU]),
        defaultPerf = PerfProfile.fromName(this[K.PERF]),
        defaultFpsCap = this[K.FPS] ?: 0,
        ashmemShim = this[K.ASHMEM] ?: true,
        navButtons = NavButtonsMode.fromName(this[K.NAV_BUTTONS]),
        screenFit = ScreenFit.fromName(this[K.SCREEN_FIT]),
        guestResolution = GuestResolution.fromName(this[K.GUEST_RESOLUTION]),
        avoidCutout = this[K.AVOID_CUTOUT] ?: false,
        guestNetwork = this[K.GUEST_NETWORK] ?: true,
        allowRootInstances = this[K.ALLOW_ROOT] ?: false,
        showTechnicalInfo = this[K.TECH_INFO] ?: false,
        engineMode = EngineMode.fromName(this[K.ENGINE]),
        privilegeMode = PrivilegeMode.fromName(this[K.PRIVILEGE]),
        customShizukuPackages = this[K.SHIZUKU_PACKAGES] ?: "",
        keepAlive = this[K.KEEP_ALIVE] ?: false,
        idleShutdownSeconds = this[K.IDLE_SHUTDOWN] ?: 60,
        logLevel = LogLevel.fromName(this[K.LOG_LEVEL]),
        logToFile = this[K.LOG_TO_FILE] ?: false,
        onboardingDone = this[K.ONBOARDING] ?: false,
        showDisplayStats = this[K.DISPLAY_STATS] ?: false,
        hvBackend = HvBackend.fromName(this[K.HV_BACKEND]),
        hvExtraArgs = this[K.HV_EXTRA_ARGS] ?: "",
        shutdownGraceSeconds = this[K.SHUTDOWN_GRACE] ?: 25,
        defaultZramMb = this[K.ZRAM] ?: 0,
        developerUnlocked = this[K.DEV_UNLOCKED] ?: false,
        onboardingVersion = this[K.ONBOARDING_VERSION] ?: if (this[K.ONBOARDING] == true) 1 else 0,
        whatsNewSeenCode = this[K.WHATS_NEW_SEEN] ?: 0,
        logBufferLines = this[K.LOG_BUFFER] ?: 6000,
        logTimestamps = this[K.LOG_TIMESTAMPS] ?: true,
        logWrapLines = this[K.LOG_WRAP] ?: true,
        terminalFontSp = this[K.TERMINAL_FONT] ?: 12,
    )

    private fun MutablePreferences.write(s: AppSettings) {
        this[K.THEME_MODE] = s.themeMode.name
        this[K.AMOLED] = s.amoled
        this[K.DYNAMIC_COLOR] = s.dynamicColor
        this[K.ACCENT] = s.accent.name
        this[K.ANIMATIONS] = s.animations.name
        this[K.LANGUAGE] = s.language
        this[K.HAPTICS] = s.haptics
        this[K.KEEP_SCREEN_ON] = s.keepScreenOn
        this[K.RAM] = s.defaultRamMb
        this[K.STORAGE] = s.defaultStorageMb
        this[K.CPU] = s.defaultCpuCores
        this[K.GPU] = s.defaultGpu.name
        this[K.PERF] = s.defaultPerf.name
        this[K.FPS] = s.defaultFpsCap
        this[K.ASHMEM] = s.ashmemShim
        this[K.NAV_BUTTONS] = s.navButtons.name
        this[K.SCREEN_FIT] = s.screenFit.name
        this[K.GUEST_RESOLUTION] = s.guestResolution.name
        this[K.AVOID_CUTOUT] = s.avoidCutout
        this[K.GUEST_NETWORK] = s.guestNetwork
        this[K.ALLOW_ROOT] = s.allowRootInstances
        this[K.TECH_INFO] = s.showTechnicalInfo
        this[K.ENGINE] = s.engineMode.name
        this[K.PRIVILEGE] = s.privilegeMode.name
        this[K.SHIZUKU_PACKAGES] = s.customShizukuPackages
        this[K.KEEP_ALIVE] = s.keepAlive
        this[K.IDLE_SHUTDOWN] = s.idleShutdownSeconds
        this[K.LOG_LEVEL] = s.logLevel.name
        this[K.LOG_TO_FILE] = s.logToFile
        this[K.ONBOARDING] = s.onboardingDone
        this[K.DISPLAY_STATS] = s.showDisplayStats
        this[K.HV_BACKEND] = s.hvBackend.name
        this[K.HV_EXTRA_ARGS] = s.hvExtraArgs
        this[K.SHUTDOWN_GRACE] = s.shutdownGraceSeconds
        this[K.ZRAM] = s.defaultZramMb
        this[K.DEV_UNLOCKED] = s.developerUnlocked
        this[K.ONBOARDING_VERSION] = s.onboardingVersion
        this[K.WHATS_NEW_SEEN] = s.whatsNewSeenCode
        this[K.LOG_BUFFER] = s.logBufferLines
        this[K.LOG_TIMESTAMPS] = s.logTimestamps
        this[K.LOG_WRAP] = s.logWrapLines
        this[K.TERMINAL_FONT] = s.terminalFontSp
    }

    private fun Preferences.toDebug() = DebugSettings(
        verboseLogging = this[K.D_VERBOSE] ?: false,
        skipSpoof = this[K.D_SKIP_SPOOF] ?: false,
        forceShizukuProbeOnStart = this[K.D_PROBE_ON_START] ?: false,
        helperCommandTimeoutScale = this[K.D_TIMEOUT_SCALE] ?: 1,
        bootTimeoutSeconds = this[K.D_BOOT_TIMEOUT] ?: 120,
        logHelperTraffic = this[K.D_HELPER_TRAFFIC] ?: false,
        simulateHelperFailure = this[K.D_SIM_FAIL] ?: false,
        simulateSlowBoot = this[K.D_SIM_SLOW] ?: false,
        disableForegroundService = this[K.D_NO_FGS] ?: false,
        extraGuestProps = this[K.D_EXTRA_PROPS] ?: "",
        forcePresenter = this[K.D_FORCE_PRESENTER] ?: -1,
        simulateRootDenied = this[K.D_SIM_ROOT_DENIED] ?: false,
        disableGuestAgent = this[K.D_NO_AGENT] ?: false,
        traceDisplayLink = this[K.D_TRACE_DISPLAY] ?: false,
        hvForceBackend = this[K.D_HV_BACKEND] ?: -1,
        hvSkipCapabilityGate = this[K.D_HV_SKIP_GATE] ?: false,
        hvCrosvmPath = this[K.D_HV_CROSVM_PATH] ?: "",
        hvExtraCmdline = this[K.D_HV_CMDLINE] ?: "",
        hiddenApiMode = this[K.D_HIDDEN_API] ?: 0,
        simulateNoHypervisor = this[K.D_SIM_NO_HV] ?: false,
        simulateAvfBlocked = this[K.D_SIM_AVF_BLOCKED] ?: false,
        logGuestConsole = this[K.D_LOG_CONSOLE] ?: true,
        logLinkTraffic = this[K.D_LOG_LINK] ?: false,
        logHostCommands = this[K.D_LOG_HOST_CMD] ?: false,
        retainRunDirs = this[K.D_RETAIN_RUN] ?: false,
        strictMode = this[K.D_STRICT] ?: false,
    )

    private fun MutablePreferences.writeDebug(d: DebugSettings) {
        this[K.D_VERBOSE] = d.verboseLogging
        this[K.D_SKIP_SPOOF] = d.skipSpoof
        this[K.D_PROBE_ON_START] = d.forceShizukuProbeOnStart
        this[K.D_TIMEOUT_SCALE] = d.helperCommandTimeoutScale
        this[K.D_BOOT_TIMEOUT] = d.bootTimeoutSeconds
        this[K.D_HELPER_TRAFFIC] = d.logHelperTraffic
        this[K.D_SIM_FAIL] = d.simulateHelperFailure
        this[K.D_SIM_SLOW] = d.simulateSlowBoot
        this[K.D_NO_FGS] = d.disableForegroundService
        this[K.D_EXTRA_PROPS] = d.extraGuestProps
        this[K.D_FORCE_PRESENTER] = d.forcePresenter
        this[K.D_SIM_ROOT_DENIED] = d.simulateRootDenied
        this[K.D_NO_AGENT] = d.disableGuestAgent
        this[K.D_TRACE_DISPLAY] = d.traceDisplayLink
        this[K.D_HV_BACKEND] = d.hvForceBackend
        this[K.D_HV_SKIP_GATE] = d.hvSkipCapabilityGate
        this[K.D_HV_CROSVM_PATH] = d.hvCrosvmPath
        this[K.D_HV_CMDLINE] = d.hvExtraCmdline
        this[K.D_HIDDEN_API] = d.hiddenApiMode
        this[K.D_SIM_NO_HV] = d.simulateNoHypervisor
        this[K.D_SIM_AVF_BLOCKED] = d.simulateAvfBlocked
        this[K.D_LOG_CONSOLE] = d.logGuestConsole
        this[K.D_LOG_LINK] = d.logLinkTraffic
        this[K.D_LOG_HOST_CMD] = d.logHostCommands
        this[K.D_RETAIN_RUN] = d.retainRunDirs
        this[K.D_STRICT] = d.strictMode
    }

    companion object {
        const val DEFAULT_RAM_MB = 1024
        const val DEFAULT_STORAGE_MB = 4096
        const val DEFAULT_CPU_CORES = 0
    }
}
