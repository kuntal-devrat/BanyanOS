package com.hexadecinull.vineos.ui.viewmodel

import android.app.ActivityManager
import android.content.Context
import androidx.annotation.StringRes
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.DevicePreset
import com.hexadecinull.vineos.data.models.DeviceSpoof
import com.hexadecinull.vineos.data.models.GpuBackend
import com.hexadecinull.vineos.data.models.InstanceSettings
import com.hexadecinull.vineos.data.models.PerfProfile
import com.hexadecinull.vineos.data.models.ROMImage
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.data.models.VMStatus
import com.hexadecinull.vineos.data.models.parsedOsType
import com.hexadecinull.vineos.data.repository.AppPreferences
import com.hexadecinull.vineos.data.repository.InstanceRepository
import com.hexadecinull.vineos.data.repository.ROMRepository
import com.hexadecinull.vineos.domain.InstanceProvisioner
import com.hexadecinull.vineos.domain.StorageSizing
import com.hexadecinull.vineos.engine.banyan.BanyanSession
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.lifecycle.HiltViewModel
import dagger.hilt.android.qualifiers.ApplicationContext
import java.io.File
import java.util.UUID
import javax.inject.Inject
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch

/** Progress of creating an instance. */
sealed class CreateInstanceState {
    data object Idle : CreateInstanceState()

    data class Creating(val progress: Float = 0f) : CreateInstanceState()

    data class Success(val instanceId: String) : CreateInstanceState()

    data class Error(@StringRes val messageRes: Int, val detail: String? = null) : CreateInstanceState()
}

/** Ready made combinations of RAM, cores and storage for the create screen. */
enum class CreatePreset(@StringRes val labelRes: Int, @StringRes val descRes: Int) {
    LIGHT(R.string.preset_light, R.string.preset_light_desc),
    BALANCED(R.string.preset_balanced, R.string.preset_balanced_desc),
    PERFORMANCE(R.string.preset_performance, R.string.preset_performance_desc),
}

/** Collects the choices on the create screen and runs the provisioner. */
@HiltViewModel
class CreateInstanceViewModel @Inject constructor(
    @ApplicationContext private val context: Context,
    private val instanceRepo: InstanceRepository,
    private val romRepo: ROMRepository,
    private val prefs: AppPreferences,
    private val provisioner: InstanceProvisioner,
) : ViewModel() {
    private val stateFlow = MutableStateFlow<CreateInstanceState>(CreateInstanceState.Idle)
    val state: StateFlow<CreateInstanceState> = stateFlow.asStateFlow()

    val readyRoms: StateFlow<List<ROMImage>> = romRepo.roms
        .map { list -> list.filter { it.isDownloaded && it.localPath != null } }
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())

    private val romFlow = MutableStateFlow<ROMImage?>(null)
    val rom: StateFlow<ROMImage?> = romFlow.asStateFlow()

    val instanceName = MutableStateFlow("")
    val selectedRamMb = MutableStateFlow(AppPreferences.DEFAULT_RAM_MB)
    val selectedStorageMb = MutableStateFlow(AppPreferences.DEFAULT_STORAGE_MB)
    val selectedCpuCores = MutableStateFlow(AppPreferences.DEFAULT_CPU_CORES)
    val selectedEmoji = MutableStateFlow("\uD83D\uDFE2")
    val selectedRoot = MutableStateFlow(false)
    val selectedPreset = MutableStateFlow(CreatePreset.BALANCED)
    val selectedGpu = MutableStateFlow<GpuBackend?>(null)
    val selectedDevice = MutableStateFlow<DevicePreset?>(null)

    private val recommendedFlow = MutableStateFlow<Pair<Int, Int>?>(null)

    /** Memory in MB and core count the tuner suggests for this phone, null until the phone has been read. */
    val recommended: StateFlow<Pair<Int, Int>?> = recommendedFlow.asStateFlow()

    val allowRootInstances: StateFlow<Boolean> = prefs.allowRootInstances
        .stateIn(viewModelScope, SharingStarted.Eagerly, false)

    val isFormValid: StateFlow<Boolean> = combineValid()

    private var defaultRam = AppPreferences.DEFAULT_RAM_MB
    private var userEditedName = false
    private var initialRomId: String? = null

    init {
        viewModelScope.launch {
            val s = prefs.settings.first()
            defaultRam = s.defaultRamMb
            selectedRamMb.value = s.defaultRamMb
            selectedStorageMb.value = s.defaultStorageMb
            selectedCpuCores.value = s.defaultCpuCores
            val autoRam = BanyanSession.autoRamMb(context, s.defaultRamMb)
            val autoCores = BanyanSession.bigCoreCount()
            recommendedFlow.value = autoRam to autoCores
        }
    }

    fun useRecommended() {
        val (ram, cores) = recommendedFlow.value ?: return
        selectedRamMb.value = ram
        selectedCpuCores.value = cores
    }

    private fun combineValid(): StateFlow<Boolean> =
        kotlinx.coroutines.flow.combine(instanceName, romFlow) { name, rom -> name.isNotBlank() && rom != null }
            .stateIn(viewModelScope, SharingStarted.Eagerly, false)

    fun start(romId: String) {
        if (initialRomId != null) return
        initialRomId = romId
        viewModelScope.launch {
            val chosen = if (romId == AUTO_ROM) readyRoms.first { it.isNotEmpty() }.first() else romRepo.getRom(romId)
            if (chosen != null && romFlow.value == null) selectRom(chosen)
        }
    }

    fun selectRom(rom: ROMImage) {
        romFlow.value = rom
        selectedEmoji.value = rom.parsedOsType.defaultEmoji
        if (!userEditedName) viewModelScope.launch { instanceName.value = uniqueName(rom.displayName) }
    }

    fun setName(value: String) {
        userEditedName = true
        instanceName.value = value
    }

    fun applyPreset(preset: CreatePreset) {
        selectedPreset.value = preset
        val deviceMb = totalDeviceRamMb()
        when (preset) {
            CreatePreset.LIGHT -> {
                selectedRamMb.value = 1024
                selectedCpuCores.value = 2
            }
            CreatePreset.BALANCED -> {
                selectedRamMb.value = defaultRam
                selectedCpuCores.value = 0
            }
            CreatePreset.PERFORMANCE -> {
                selectedRamMb.value = (deviceMb / 2 / 512 * 512).coerceIn(2048, 6144)
                selectedCpuCores.value = 0
            }
        }
    }

    fun createInstance() {
        val selectedRom = romFlow.value ?: return
        if (stateFlow.value is CreateInstanceState.Creating) return
        val romFile = selectedRom.localPath?.let { File(it) }?.takeIf { it.isFile }
        if (romFile == null) {
            stateFlow.value = CreateInstanceState.Error(R.string.create_error_not_downloaded)
            return
        }
        stateFlow.value = CreateInstanceState.Creating()
        VineLog.action("Creating an instance from ${selectedRom.displayName}")

        viewModelScope.launch {
            val instanceId = UUID.randomUUID().toString()
            val storage = StorageSizing.clamp(selectedStorageMb.value, StorageSizing.maxMb(provisioner.freeBytes()))
            val result = provisioner.create(
                vrom = romFile,
                instanceId = instanceId,
                supportedAbis = selectedRom.supportedAbis,
                osType = selectedRom.osType,
            ) { progress ->
                stateFlow.value = CreateInstanceState.Creating(progress.fraction)
            }
            result.onFailure { error ->
                VineLog.e(VineLog.TAG_ENGINE, "Instance creation failed", error)
                stateFlow.value = CreateInstanceState.Error(R.string.create_error_failed, error.message)
            }
            result.onSuccess { dir ->
                val preset = selectedPreset.value
                val device = selectedDevice.value
                val settings = InstanceSettings(
                    gpu = selectedGpu.value?.name.orEmpty(),
                    perf = when (preset) {
                        CreatePreset.LIGHT -> PerfProfile.BATTERY.name
                        CreatePreset.BALANCED -> ""
                        CreatePreset.PERFORMANCE -> PerfProfile.PERFORMANCE.name
                    },
                    spoof = if (device != null) DeviceSpoof().withPreset(device).withFreshIdentifiers() else DeviceSpoof(),
                    osType = selectedRom.osType,
                    guestBackend = selectedRom.parsedOsType.defaultBackend.id,
                    imageFormat = selectedRom.imageFormat,
                )
                val instance = VMInstance(
                    id = instanceId,
                    name = instanceName.value.trim(),
                    romId = selectedRom.id,
                    romVersion = selectedRom.androidVersion,
                    storagePath = dir.absolutePath,
                    status = VMStatus.STOPPED,
                    ramMb = selectedRamMb.value,
                    cpuCores = selectedCpuCores.value,
                    storageMb = storage,
                    androidVersionDisplay = selectedRom.displayName,
                    isRooted = allowRootInstances.value && selectedRoot.value,
                    iconEmoji = selectedEmoji.value,
                    settingsJson = settings.encode(),
                )
                instanceRepo.save(instance)
                stateFlow.value = CreateInstanceState.Success(instanceId)
            }
        }
    }

    fun resetState() {
        stateFlow.value = CreateInstanceState.Idle
    }

    private suspend fun uniqueName(base: String): String {
        val taken = instanceRepo.observeAll().first().map { it.name }.toSet()
        if (base !in taken) return base
        var n = 2
        while ("$base $n" in taken) n++
        return "$base $n"
    }

    private fun totalDeviceRamMb(): Int {
        val info = ActivityManager.MemoryInfo()
        (context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager)?.getMemoryInfo(info)
        return (info.totalMem / (1024 * 1024)).toInt().coerceAtLeast(2048)
    }

    companion object {
        const val AUTO_ROM = "auto"
    }
}
