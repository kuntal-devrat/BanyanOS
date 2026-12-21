package com.hexadecinull.vineos.ui.viewmodel

import android.app.ActivityManager
import android.content.Context
import android.os.Build
import android.os.StatFs
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.BuildConfig
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.repository.AppPreferences
import com.hexadecinull.vineos.domain.DeveloperMode
import com.hexadecinull.vineos.engine.banyan.BanyanEngine
import com.hexadecinull.vineos.util.GpuSupport
import dagger.hilt.android.lifecycle.HiltViewModel
import dagger.hilt.android.qualifiers.ApplicationContext
import javax.inject.Inject
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

data class AboutInfoItem(val label: String, val value: String)

data class AboutInfoSection(val title: String, val items: List<AboutInfoItem>)

data class Contributor(val name: String, val roleRes: Int, val url: String? = null)

data class Credit(val name: String, val noteRes: Int, val url: String)

object ProjectLinks {
    const val WEBSITE = "https://github.com/kuntal-devrat/BanyanOS"
    const val SOURCE = "https://github.com/kuntal-devrat/BanyanOS"
    const val DOCS = "https://github.com/kuntal-devrat/BanyanOS#readme"
    const val DISCORD = "https://github.com/kuntal-devrat/BanyanOS/discussions"
    const val ISSUES = "https://github.com/kuntal-devrat/BanyanOS/issues"
    const val CHANGELOG = "https://github.com/kuntal-devrat/BanyanOS/releases"
    const val CONTRIBUTORS = "https://github.com/kuntal-devrat/BanyanOS/graphs/contributors"
    const val DEVELOPER = "https://github.com/kuntal-devrat"
    const val UPSTREAM = "https://gitlab.com/Hexadecinull/VineOS/VineOS"
    const val LICENSE = "https://www.gnu.org/licenses/gpl-3.0.html"
    const val BOX64 = "https://github.com/ptitSeb/box64"
    const val FEX = "https://github.com/FEX-Emu/FEX"
    const val HANGOVER = "https://github.com/AndreRH/hangover"
    const val DXVK = "https://github.com/doitsujin/dxvk"
    const val VKD3D = "https://github.com/HansKristian-Work/vkd3d-proton"
    const val PROTON = "https://github.com/GloriousEggroll/proton-ge-custom"
    const val DROIDDECK = "https://github.com/Droid-Deck/DroidDeck"
}

object ProjectPeople {
    const val DEVELOPER_NAME = "BanyanOS (based on VineOS)"

    val contributors: List<Contributor> = listOf(
        Contributor("kuntal-devrat", R.string.about_role_creator, ProjectLinks.DEVELOPER),
        Contributor("Hexadecinull", R.string.about_role_suggestion_spoof, ProjectLinks.UPSTREAM),
    )
}

object ProjectCredits {
    val list: List<Credit> = listOf(
        Credit("Box64 (+ Box32)", R.string.about_credit_vectras, ProjectLinks.BOX64),
        Credit("FEX-Emu", R.string.about_credit_podroid, ProjectLinks.FEX),
        Credit("DroidDeck (GPL-3.0)", R.string.about_credit_vectras, ProjectLinks.DROIDDECK),
        Credit("Hangover / GE-Proton", R.string.about_credit_podroid, ProjectLinks.PROTON),
        Credit("DXVK / VKD3D-Proton", R.string.about_credit_vectras, ProjectLinks.DXVK),
    )
}

@HiltViewModel
class AboutViewModel @Inject constructor(
    @ApplicationContext private val context: Context,
    private val banyan: BanyanEngine,
    private val developerMode: DeveloperMode,
    prefs: AppPreferences,
) : ViewModel() {
    val developerEnabled: StateFlow<Boolean> =
        developerMode.enabled.stateIn(viewModelScope, SharingStarted.Eagerly, BuildConfig.DEBUG)

    val haptics: StateFlow<Boolean> =
        prefs.settings.map { it.haptics }.stateIn(viewModelScope, SharingStarted.Eagerly, true)

    private val _sections = MutableStateFlow<List<AboutInfoSection>>(emptyList())
    val sections: StateFlow<List<AboutInfoSection>> = _sections.asStateFlow()

    init {
        refresh()
    }

    fun refresh() {
        viewModelScope.launch {
            _sections.value = withContext(Dispatchers.IO) { buildSections() }
        }
    }

    fun setDeveloper(on: Boolean) {
        viewModelScope.launch { if (on) developerMode.unlock() else developerMode.lock() }
    }

    fun deviceReport(onReady: (String) -> Unit) {
        viewModelScope.launch { onReady(banyan.diagnosticReport()) }
    }

    private fun buildSections(): List<AboutInfoSection> {
        val s = banyan.summary()
        val gpu = runCatching { GpuSupport.detect(context) }.getOrNull()
        val am = context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
        val mi = ActivityManager.MemoryInfo()
        am?.getMemoryInfo(mi)
        val stat = runCatching { StatFs(context.filesDir.path) }.getOrNull()
        val freeGb = stat?.let { "%.1f GB".format(it.availableBytes / 1_073_741_824.0) } ?: "unknown"
        return listOf(
            AboutInfoSection(
                "Banyan Engine",
                listOf(
                    AboutInfoItem("Engine", "Banyan Engine (single rootless engine)"),
                    AboutInfoItem("Root / Shizuku / AVF", "Not required"),
                    AboutInfoItem("GPU Tier", "${s.gpuName} -> ${s.gpuTier}"),
                    AboutInfoItem("Installed tiles", "${s.tilesBytesUsed / (1024L * 1024L)} MB"),
                    AboutInfoItem("Seccomp Probe", if (s.hasSeccompProbe) "Available" else "Missing"),
                    AboutInfoItem("User-Space ELF Loader", if (s.hasElfLoader) "Available" else "Missing"),
                    AboutInfoItem("Legacy ISO Tile", if (s.hasLegacyQemu) "Available" else "Not installed"),
                ),
            ),
            AboutInfoSection(
                "Device",
                listOf(
                    AboutInfoItem("Model", "${Build.MANUFACTURER} ${Build.MODEL}"),
                    AboutInfoItem("Android", "${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})"),
                    AboutInfoItem("ABI", "${s.primaryAbi} (32-bit HW: ${s.supports32BitHardware})"),
                    AboutInfoItem("CPU", "${s.cpuCount} cores (${s.bigCores} performance)"),
                    AboutInfoItem("RAM", "${mi.totalMem / (1024L * 1024L)} MB"),
                    AboutInfoItem("Free storage", freeGb),
                    AboutInfoItem("Vulkan", gpu?.vulkanVersion?.ifBlank { "n/a" } ?: "n/a"),
                ),
            ),
            AboutInfoSection(
                "Versions",
                listOf(
                    AboutInfoItem("App", "BanyanOS ${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE})"),
                    AboutInfoItem("Build", if (BuildConfig.DEBUG) "debug" else "release"),
                ),
            ),
        )
    }
}
