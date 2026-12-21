package com.hexadecinull.vineos.engine.banyan

import android.content.Context
import com.hexadecinull.vineos.data.models.RuntimeLayer
import com.hexadecinull.vineos.data.models.RuntimeLayerCatalog
import dagger.hilt.android.qualifiers.ApplicationContext
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import java.util.concurrent.TimeUnit
import javax.inject.Inject
import javax.inject.Singleton
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import okhttp3.Request

sealed interface TileState {
    data object NotInstalled : TileState
    data object BuiltIn : TileState
    data class Downloading(val progress: Float) : TileState
    data object Verifying : TileState
    data class Installed(val bytesOnDisk: Long) : TileState
    data class Failed(val message: String) : TileState
}

/** Downloads, SHA-256 verifies, tracks, and removes on-demand Banyan translation tiles. */
@Singleton
class TileManager @Inject constructor(
    @ApplicationContext private val context: Context,
) {
    private val tilesRoot = File(context.filesDir, "tiles").also { it.mkdirs() }
    private val nativeDir = File(context.applicationInfo.nativeLibraryDir)
    private val client = OkHttpClient.Builder()
        .connectTimeout(30, TimeUnit.SECONDS)
        .readTimeout(120, TimeUnit.SECONDS)
        .followRedirects(true)
        .build()

    private val _states = MutableStateFlow<Map<String, TileState>>(emptyMap())
    val states: StateFlow<Map<String, TileState>> = _states.asStateFlow()

    init {
        refreshAll()
    }

    fun refreshAll() {
        val map = mutableMapOf<String, TileState>()
        for (layer in RuntimeLayerCatalog.all) {
            map[layer.id] = detectState(layer)
        }
        _states.value = map
    }

    fun stateOf(layerId: String): TileState = _states.value[layerId] ?: TileState.NotInstalled

    fun tileDir(layerId: String): File = File(tilesRoot, layerId)

    fun totalBytesUsed(): Long = runCatching {
        tilesRoot.walkBottomUp().filter { it.isFile }.sumOf { it.length() }
    }.getOrDefault(0L)

    suspend fun download(layer: RuntimeLayer): Result<Unit> = withContext(Dispatchers.IO) {
        if (layer.downloadUrl.isBlank()) {
            return@withContext Result.failure(IllegalStateException("${layer.displayName} has no direct archive URL yet."))
        }
        if (layer.downloadUrl.contains("/releases/tag/")) {
            return@withContext Result.failure(
                IllegalStateException("${layer.displayName} currently links to a source release tag; prebuilt tile packaging is pending."),
            )
        }

        val dir = tileDir(layer.id).also { it.mkdirs() }
        val fileName = layer.downloadUrl.substringAfterLast('/').ifBlank { "${layer.id}.bin" }
        val partFile = File(dir, "$fileName.part")
        val finalFile = File(dir, fileName)

        update(layer.id, TileState.Downloading(0f))
        try {
            val req = Request.Builder()
                .url(layer.downloadUrl)
                .header("User-Agent", "BanyanOS-TileManager/1.0")
                .build()
            client.newCall(req).execute().use { resp ->
                if (!resp.isSuccessful) throw IOException("HTTP ${resp.code}: ${resp.message}")
                val body = resp.body
                val total = body.contentLength().takeIf { it > 0 } ?: layer.sizeBytes
                var copied = 0L
                val buf = ByteArray(64 * 1024)
                body.byteStream().use { inp ->
                    partFile.outputStream().buffered().use { out ->
                        while (true) {
                            val read = inp.read(buf)
                            if (read < 0) break
                            out.write(buf, 0, read)
                            copied += read
                            if (total > 0) update(layer.id, TileState.Downloading((copied.toFloat() / total).coerceIn(0f, 1f)))
                        }
                    }
                }
            }

            if (layer.sha256.isNotBlank()) {
                update(layer.id, TileState.Verifying)
                val actual = sha256(partFile)
                if (!actual.equals(layer.sha256, ignoreCase = true)) {
                    partFile.delete()
                    throw IOException("SHA-256 mismatch for ${layer.displayName}")
                }
            }

            if (finalFile.exists()) finalFile.delete()
            if (!partFile.renameTo(finalFile)) {
                partFile.copyTo(finalFile, overwrite = true)
                partFile.delete()
            }
            update(layer.id, TileState.Installed(finalFile.length()))
            Result.success(Unit)
        } catch (t: Throwable) {
            partFile.delete()
            val msg = t.message ?: "Download failed"
            update(layer.id, TileState.Failed(msg))
            Result.failure(t)
        }
    }

    fun remove(layerId: String) {
        tileDir(layerId).deleteRecursively()
        val layer = RuntimeLayerCatalog.all.firstOrNull { it.id == layerId }
        update(layerId, if (layer != null) detectState(layer) else TileState.NotInstalled)
    }

    private fun detectState(layer: RuntimeLayer): TileState {
        if (layer.id == "dynarmic-a32" && File(nativeDir, "libbanyan_a32.so").exists()) {
            return TileState.BuiltIn
        }
        if (layer.id == "qemu-arm-user" && File(nativeDir, "libqemu_arm.so").exists()) {
            return TileState.BuiltIn
        }
        val dir = tileDir(layer.id)
        val size = dir.takeIf { it.isDirectory }
            ?.walkBottomUp()
            ?.filter { it.isFile && !it.name.endsWith(".part") }
            ?.sumOf { it.length() }
            ?: 0L
        return if (size > 0L) TileState.Installed(size) else TileState.NotInstalled
    }

    private fun update(id: String, state: TileState) {
        _states.value = _states.value + (id to state)
    }

    companion object {
        fun sha256(file: File): String {
            val md = MessageDigest.getInstance("SHA-256")
            val buf = ByteArray(1024 * 1024)
            file.inputStream().use { inp ->
                while (true) {
                    val n = inp.read(buf)
                    if (n <= 0) break
                    md.update(buf, 0, n)
                }
            }
            return md.digest().joinToString("") { "%02x".format(it) }
        }
    }
}
