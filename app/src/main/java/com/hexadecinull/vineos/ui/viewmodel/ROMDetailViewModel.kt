package com.hexadecinull.vineos.ui.viewmodel

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.hexadecinull.vineos.data.models.AbiCompat
import com.hexadecinull.vineos.data.models.DownloadProgress
import com.hexadecinull.vineos.data.models.ROMImage
import com.hexadecinull.vineos.data.models.RuntimeLayer
import com.hexadecinull.vineos.data.repository.ROMRepository
import com.hexadecinull.vineos.engine.banyan.TileManager
import com.hexadecinull.vineos.engine.banyan.TileState
import dagger.hilt.android.lifecycle.HiltViewModel
import javax.inject.Inject
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch

data class ROMDetailUiState(
    val rom: ROMImage? = null,
    val progress: DownloadProgress? = null,
    val runMode: AbiCompat.RunMode = AbiCompat.RunMode.UNAVAILABLE,
    val error: String? = null,
    val tileStates: Map<String, TileState> = emptyMap(),
)

/** One ROM/OS profile: its download state and its on-demand Banyan translation tiles. */
@HiltViewModel
class ROMDetailViewModel @Inject constructor(
    private val romRepo: ROMRepository,
    private val tileManager: TileManager,
) : ViewModel() {
    private val romIdFlow = MutableStateFlow("")

    val uiState: StateFlow<ROMDetailUiState> = combine(
        romIdFlow,
        romRepo.roms,
        romRepo.downloadProgress,
        romRepo.downloadError,
        tileManager.states,
    ) { romId, roms, progress, downloadError, tileStates ->
        val rom = roms.find { it.id == romId }
        ROMDetailUiState(
            rom = rom,
            progress = progress[romId],
            runMode = rom?.let { AbiCompat.romRunMode(it, native32 = AbiCompat.host32bitNative()) } ?: AbiCompat.RunMode.UNAVAILABLE,
            error = downloadError,
            tileStates = tileStates,
        )
    }.stateIn(viewModelScope, SharingStarted.WhileSubscribed(), ROMDetailUiState())

    fun clearError() {
        romRepo.clearDownloadError()
    }

    fun load(id: String) {
        romIdFlow.value = id
        romRepo.clearDownloadError()
        tileManager.refreshAll()
        if (romRepo.getRom(id) == null) {
            viewModelScope.launch { romRepo.fetchManifest() }
        }
    }

    fun download() {
        val rom = romRepo.getRom(romIdFlow.value) ?: return
        viewModelScope.launch { romRepo.download(rom, onProgress = {}) }
    }

    fun delete() {
        val rom = romRepo.getRom(romIdFlow.value) ?: return
        viewModelScope.launch { romRepo.delete(rom) }
    }

    fun downloadTile(layer: RuntimeLayer) {
        viewModelScope.launch { tileManager.download(layer) }
    }

    fun removeTile(layerId: String) {
        tileManager.remove(layerId)
    }
}
