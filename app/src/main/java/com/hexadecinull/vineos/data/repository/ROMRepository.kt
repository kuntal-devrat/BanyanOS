package com.hexadecinull.vineos.data.repository

import android.content.Context
import android.net.Uri
import android.os.StatFs
import android.provider.OpenableColumns
import com.hexadecinull.vineos.data.models.AbiCompat
import com.hexadecinull.vineos.data.models.AbiSpec
import com.hexadecinull.vineos.data.models.DownloadProgress
import com.hexadecinull.vineos.data.models.GuestOsType
import com.hexadecinull.vineos.data.models.GuestProfiles
import com.hexadecinull.vineos.data.models.ImageFormat
import com.hexadecinull.vineos.data.models.ROMDownloadState
import com.hexadecinull.vineos.data.models.ROMImage
import dagger.hilt.android.qualifiers.ApplicationContext
import java.io.File
import java.security.MessageDigest
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import java.util.zip.ZipFile
import javax.inject.Inject
import javax.inject.Singleton
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.withContext
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import okhttp3.OkHttpClient
import okhttp3.Request

/** Everything about ROM images: the online catalogue, downloads with checksums, and ROMs imported from storage. [roms] merges both lists. */
@Singleton
class ROMRepository @Inject constructor(@ApplicationContext private val context: Context, private val httpClient: OkHttpClient) {
    private val romsDir = File(context.filesDir, "roms").also { it.mkdirs() }
    private val localRomsFile = File(romsDir, "local_roms.json")
    private val json = Json { ignoreUnknownKeys = true }

    /** Hashing a multi gigabyte file is slow, so a result is remembered per file size and modification time. */
    private val verifyCache = ConcurrentHashMap<String, Boolean>()

    private val _manifestRoms = MutableStateFlow<List<ROMImage>>(emptyList())
    private val _localRoms = MutableStateFlow(loadLocalRoms())
    private val _builtInProfiles = MutableStateFlow(enrichBuiltIn(GuestProfiles.builtIn))
    val roms: Flow<List<ROMImage>> = combine(_manifestRoms, _localRoms, _builtInProfiles) { manifest, local, profiles ->
        manifest + local + profiles
    }

    private val _downloadProgress = MutableStateFlow<Map<String, DownloadProgress>>(emptyMap())
    val downloadProgress: Flow<Map<String, DownloadProgress>> = _downloadProgress.asStateFlow()

    private val _downloadError = MutableStateFlow<String?>(null)
    val downloadError: StateFlow<String?> = _downloadError.asStateFlow()

    fun clearDownloadError() {
        _downloadError.value = null
    }

    private fun enrichBuiltIn(list: List<ROMImage>): List<ROMImage> = list.map { rom ->
        val localFile = File(romsDir, romFileName(rom))
        val present = localFile.exists() && localFile.length() > 0L
        val valid = present && (rom.sha256.isBlank() || verifyFile(localFile, rom.sha256))
        if (rom.downloadUrl.isBlank()) {
            rom
        } else {
            rom.copy(
                localPath = if (present) localFile.absolutePath else null,
                isDownloaded = valid,
                downloadState = when {
                    valid -> ROMDownloadState.READY
                    present -> ROMDownloadState.CORRUPTED
                    else -> ROMDownloadState.NOT_DOWNLOADED
                },
            )
        }
    }

    private fun romExtension(rom: ROMImage): String {
        val urlPath = rom.downloadUrl.substringBefore('?').removeSuffix("/download").lowercase()
        if (urlPath.endsWith(".zip")) return ".zip"
        val matched = ImageFormat.entries.flatMap { it.extensions }.firstOrNull { urlPath.endsWith(it) }
        if (matched != null) return matched
        return ImageFormat.fromId(rom.imageFormat).extensions.firstOrNull() ?: ".vrom"
    }

    private fun romFileName(rom: ROMImage): String = "${rom.id}${romExtension(rom)}"

    private fun rewriteLegacyMirrorUrl(url: String): String {
        val deadPrefix = "https://vineos.hexadecinull.dpdns.org/roms/"
        if (url.startsWith(deadPrefix)) {
            val file = url.removePrefix(deadPrefix).substringBefore('?')
            return "https://sourceforge.net/projects/vineos-android-roms/files/$file/download"
        }
        return url
    }

    /** Downloads the catalogue and marks each entry as missing, downloaded or damaged by checking the files already on disk. */
    suspend fun fetchManifest(): Result<List<ROMImage>> = withContext(Dispatchers.IO) {
        runCatching {
            val request = Request.Builder().url(MANIFEST_URL).build()
            val body = httpClient.newCall(request).execute().use { response ->
                if (!response.isSuccessful) error("HTTP ${response.code}")
                response.body.string()
            }
            val text = body.trimStart('\uFEFF', ' ', '\t', '\r', '\n')
            if (!text.startsWith("{")) error("SourceForge sent a web page instead of the ROM list, try again in a few minutes")
            val manifest = json.decodeFromString<ROMManifest>(text)
            val enriched = manifest.roms
                .filter { raw -> raw.supportedAbis.none { it == AbiCompat.X86 || it == AbiCompat.X86_64 } && raw.apiLevel in 14..20 }
                .map { raw ->
                val rom = raw.copy(downloadUrl = rewriteLegacyMirrorUrl(raw.downloadUrl))
                val localFile = File(romsDir, romFileName(rom))
                val present = localFile.exists()
                val valid = present && verifyFile(localFile, rom.sha256)
                rom.copy(
                    localPath = if (present) localFile.absolutePath else null,
                    isDownloaded = valid,
                    downloadState = when {
                        valid -> ROMDownloadState.READY
                        present -> ROMDownloadState.CORRUPTED
                        else -> ROMDownloadState.NOT_DOWNLOADED
                    },
                )
            }
            _manifestRoms.value = enriched
            enriched
        }
    }

    /** Downloads into a .part file and renames it once the checksum matches. Progress is reported a few times per second. */
    suspend fun download(rom: ROMImage, onProgress: (DownloadProgress) -> Unit): Result<File> = withContext(Dispatchers.IO) {
        val fileName = romFileName(rom)
        val dest = File(romsDir, fileName)
        val part = File(romsDir, "$fileName.part")
        _downloadError.value = null
        runCatching {
            val resolvedUrl = rewriteLegacyMirrorUrl(rom.downloadUrl)
            if (resolvedUrl.isBlank()) error("No download URL configured for ${rom.displayName}")
            val free = StatFs(romsDir.path).availableBytes
            if (rom.sizeBytes > 0 && free < rom.sizeBytes + MIN_FREE_BYTES) {
                error("Not enough free storage. This file needs ${rom.sizeBytes / MB} MB and ${free / MB} MB are free.")
            }
            updateProgress(rom.id, 0L, rom.sizeBytes, ROMDownloadState.DOWNLOADING)

            val digest = MessageDigest.getInstance("SHA-256")
            var lastError: Throwable? = null
            var downloadedOk = false
            for (attempt in 1..MAX_DOWNLOAD_ATTEMPTS) {
                try {
                    digest.reset()
                    val request = Request.Builder()
                        .url(resolvedUrl)
                        .header("User-Agent", "BanyanOS/0.3.0 (Android)")
                        .build()
                    httpClient.newCall(request).execute().use { response ->
                        if (!response.isSuccessful) error("Download failed (HTTP ${response.code})")
                        if (response.header("Content-Type").orEmpty().startsWith("text/html", ignoreCase = true)) {
                            error("Server sent a web page instead of the file. Try again in a few minutes.")
                        }
                        val body = response.body
                        val totalBytes = body.contentLength().takeIf { it > 0 } ?: rom.sizeBytes

                        part.outputStream().buffered(BUFFER_SIZE).use { out ->
                            body.byteStream().buffered(BUFFER_SIZE).use { input ->
                                var downloaded = 0L
                                var lastReportMs = 0L
                                val buf = ByteArray(BUFFER_SIZE)
                                var read: Int
                                while (input.read(buf).also { read = it } != -1) {
                                    out.write(buf, 0, read)
                                    digest.update(buf, 0, read)
                                    downloaded += read
                                    val now = System.currentTimeMillis()
                                    if (now - lastReportMs >= PROGRESS_INTERVAL_MS) {
                                        lastReportMs = now
                                        updateProgress(rom.id, downloaded, totalBytes, ROMDownloadState.DOWNLOADING)
                                        onProgress(DownloadProgress(rom.id, downloaded, totalBytes, ROMDownloadState.DOWNLOADING))
                                    }
                                }
                            }
                        }
                    }
                    downloadedOk = true
                    break
                } catch (e: java.io.IOException) {
                    lastError = e
                    part.delete()
                    if (attempt < MAX_DOWNLOAD_ATTEMPTS) {
                        kotlinx.coroutines.delay(RETRY_DELAY_MS * attempt)
                    }
                }
            }
            if (!downloadedOk) {
                val msg = if (lastError is java.net.UnknownHostException) {
                    "DNS lookup failed for ${resolvedUrl.substringAfter("://").substringBefore('/')}. Check mobile data/Wi-Fi and tap Download again."
                } else {
                    lastError?.message ?: "Download failed for ${rom.displayName}"
                }
                error(msg)
            }

            updateProgress(rom.id, rom.sizeBytes, rom.sizeBytes, ROMDownloadState.VERIFYING)
            val actual = digest.digest().joinToString("") { "%02x".format(it) }
            if (rom.sha256.isNotBlank() && !actual.equals(rom.sha256, ignoreCase = true)) {
                part.delete()
                updateProgress(rom.id, 0L, rom.sizeBytes, ROMDownloadState.CORRUPTED)
                error("SHA-256 verification failed for ${rom.id}")
            }
            dest.delete()
            if (!part.renameTo(dest)) error("Could not save the downloaded file")

            updateProgress(rom.id, dest.length(), dest.length(), ROMDownloadState.READY)
            refreshROM(rom.id, dest)
            dest
        }.onFailure { err ->
            part.delete()
            _downloadError.value = err.message ?: "Download failed for ${rom.displayName}"
            if (_downloadProgress.value[rom.id]?.state != ROMDownloadState.CORRUPTED) {
                updateProgress(rom.id, 0L, rom.sizeBytes, ROMDownloadState.NOT_DOWNLOADED)
            }
        }
    }

    suspend fun delete(rom: ROMImage) = withContext(Dispatchers.IO) {
        if (rom.isLocal) {
            rom.localPath?.let { File(it).delete() }
            _localRoms.value = _localRoms.value.filterNot { it.id == rom.id }
            saveLocalRoms()
        } else {
            File(romsDir, romFileName(rom)).delete()
            refreshROM(rom.id, null)
        }
    }

    /** Copies a .vrom, .iso, disk image (.qcow2/.img/.raw), or rootfs tarball into the app folder and registers it. */
    suspend fun importLocalRom(sourceUri: Uri, osTypeOverride: GuestOsType? = null): Result<ROMImage> = withContext(Dispatchers.IO) {
        val fileName = resolveDisplayName(sourceUri) ?: "imported.vrom"
        val format = ImageFormat.fromFileName(fileName) ?: ImageFormat.VROM
        val ext = format.extensions.firstOrNull { fileName.lowercase().endsWith(it) } ?: ".vrom"
        val id = "local-${UUID.randomUUID()}"
        val dest = File(romsDir, "$id$ext")
        runCatching {
            val digest = MessageDigest.getInstance("SHA-256")
            context.contentResolver.openInputStream(sourceUri)?.use { input ->
                dest.outputStream().buffered(BUFFER_SIZE).use { output ->
                    val buf = ByteArray(BUFFER_SIZE)
                    var read: Int
                    while (input.read(buf).also { read = it } != -1) {
                        output.write(buf, 0, read)
                        digest.update(buf, 0, read)
                    }
                }
            } ?: error("Could not open the selected file")

            val sha256 = digest.digest().joinToString("") { "%02x".format(it) }
            val rom = when (format) {
                ImageFormat.VROM -> {
                    val entry = runCatching { readVromManifest(dest) }.getOrNull()
                        ?: error("Not a valid .vrom file (missing or unreadable manifest.json)")
                    val inferredOs = osTypeOverride ?: if (entry.apiLevel in 14..20) GuestOsType.ANDROID_LEGACY else GuestOsType.ANDROID
                    val abiSpec = AbiSpec.parse(entry.abi, entry.supportedAbis)
                    ROMImage(
                        id = id,
                        displayName = entry.displayName,
                        androidVersion = entry.androidVersion,
                        apiLevel = entry.apiLevel,
                        description = "Imported from device storage",
                        downloadUrl = "",
                        sha256 = sha256,
                        sizeBytes = dest.length(),
                        supportedAbis = entry.supportedAbis,
                        abiNative = abiSpec?.native.orEmpty(),
                        bridgeIsas = abiSpec?.bridgeIsas.orEmpty(),
                        has32BitSupport = entry.has32BitSupport,
                        releaseDate = entry.releaseDate,
                        engines = entry.engines.filter { it == "container" || it == "hv" }.ifEmpty {
                            if (entry.hv != null) listOf("container", "hv") else listOf("container")
                        },
                        isLocal = true,
                        localPath = dest.absolutePath,
                        isDownloaded = true,
                        downloadState = ROMDownloadState.READY,
                        osType = inferredOs.id,
                        imageFormat = ImageFormat.VROM.id,
                    )
                }
                ImageFormat.ISO, ImageFormat.DISK_IMAGE, ImageFormat.ROOTFS_TAR -> {
                    val osType = osTypeOverride ?: GuestProfiles.inferOsTypeFromFileName(fileName, format)
                    val abis = when (osType) {
                        GuestOsType.ANDROID_LEGACY -> listOf(AbiCompat.X86, AbiCompat.ARMEABI_V7A)
                        GuestOsType.STEAMOS_OS -> listOf(AbiCompat.X86_64)
                        GuestOsType.WINDOWS_OS, GuestOsType.STEAMOS_CLIENT -> listOf(AbiCompat.X86_64, AbiCompat.ARM64_V8A)
                        GuestOsType.WINDOWS_APP -> listOf(AbiCompat.X86_64, AbiCompat.X86)
                        GuestOsType.ANDROID -> listOf(AbiCompat.ARM64_V8A, AbiCompat.ARMEABI_V7A)
                    }
                    ROMImage(
                        id = id,
                        displayName = fileName.removeSuffix(ext).ifBlank { osType.displayLabel },
                        androidVersion = osType.shortLabel,
                        apiLevel = if (osType == GuestOsType.ANDROID_LEGACY) 19 else 0,
                        description = "Imported ${format.displayName} from device storage",
                        downloadUrl = "",
                        sha256 = sha256,
                        sizeBytes = dest.length(),
                        supportedAbis = abis,
                        has32BitSupport = true,
                        releaseDate = "Local import",
                        engines = if (format == ImageFormat.ROOTFS_TAR) listOf("container") else emptyList(),
                        isLocal = true,
                        localPath = dest.absolutePath,
                        isDownloaded = true,
                        downloadState = ROMDownloadState.READY,
                        osType = osType.id,
                        imageFormat = format.id,
                    )
                }
            }

            _localRoms.value = _localRoms.value + rom
            saveLocalRoms()
            rom
        }.onFailure { dest.delete() }
    }

    private fun resolveDisplayName(uri: Uri): String? = runCatching {
        context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
            if (cursor.moveToFirst()) {
                val idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                if (idx >= 0) cursor.getString(idx) else null
            } else {
                null
            }
        }
    }.getOrNull() ?: uri.lastPathSegment?.substringAfterLast('/')

    private fun readVromManifest(vromFile: File): VromManifestEntry {
        ZipFile(vromFile).use { zip ->
            val entry = zip.getEntry("manifest.json") ?: error("manifest.json not found in archive")
            val text = zip.getInputStream(entry).bufferedReader().use { it.readText() }
            return json.decodeFromString(text)
        }
    }

    private fun loadLocalRoms(): List<ROMImage> {
        if (!localRomsFile.exists()) return emptyList()
        return runCatching { json.decodeFromString<List<ROMImage>>(localRomsFile.readText()) }.getOrDefault(emptyList())
    }

    private fun saveLocalRoms() {
        runCatching { localRomsFile.writeText(json.encodeToString(_localRoms.value)) }
    }

    /** The file of a downloaded or imported ROM, or null when it is not on disk. */
    fun getROMFile(romId: String): File? {
        val known = listOf(".zip", ".vrom", ".img", ".raw", ".qcow2", ".iso", ".tar.zst", ".tar.xz", ".tar.gz", ".tgz", ".tar")
        return known.asSequence().map { File(romsDir, "$romId$it") }.firstOrNull { it.exists() }
    }

    fun getRom(romId: String): ROMImage? = (_manifestRoms.value + _localRoms.value + _builtInProfiles.value).find { it.id == romId }

    private fun hashFile(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().buffered(BUFFER_SIZE).use { stream ->
            val buf = ByteArray(BUFFER_SIZE)
            var read: Int
            while (stream.read(buf).also { read = it } != -1) digest.update(buf, 0, read)
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }

    private fun verifyFile(file: File, expectedSha256: String): Boolean {
        if (!file.exists()) return false
        val key = "${file.absolutePath}|${file.length()}|${file.lastModified()}|$expectedSha256"
        return verifyCache.getOrPut(key) { hashFile(file).equals(expectedSha256, ignoreCase = true) }
    }

    private fun updateProgress(romId: String, downloaded: Long, total: Long, state: ROMDownloadState) {
        _downloadProgress.value = _downloadProgress.value + (romId to DownloadProgress(romId, downloaded, total, state))
    }

    private fun refreshROM(romId: String, localFile: File?) {
        val update: (ROMImage) -> ROMImage = { rom ->
            if (rom.id == romId) {
                rom.copy(
                    localPath = localFile?.absolutePath,
                    isDownloaded = localFile != null,
                    downloadState = if (localFile != null) ROMDownloadState.READY else ROMDownloadState.NOT_DOWNLOADED,
                )
            } else {
                rom
            }
        }
        _manifestRoms.value = _manifestRoms.value.map(update)
        _builtInProfiles.value = _builtInProfiles.value.map(update)
    }

    /** The fields of manifest.json inside a .vrom file that the ROM list needs. */
    @Serializable
    private data class VromManifestEntry(
        val displayName: String,
        val androidVersion: String,
        val apiLevel: Int,
        val supportedAbis: List<String>,
        val has32BitSupport: Boolean = false,
        val releaseDate: String = "",
        val engines: List<String> = emptyList(),
        val hv: JsonObject? = null,
        val abi: JsonObject? = null,
    )

    companion object {
        /** The ROM list in the VineOS Android ROMs project on SourceForge, which redirects to a mirror. */
        internal const val MANIFEST_URL = "https://sourceforge.net/projects/vineos-android-roms/files/manifest.json/download"
        private const val BUFFER_SIZE = 64 * 1024
        private const val MAX_DOWNLOAD_ATTEMPTS = 3
        private const val RETRY_DELAY_MS = 1200L
        private const val PROGRESS_INTERVAL_MS = 250L
        private const val MB = 1024L * 1024L
        private const val MIN_FREE_BYTES = 256L * MB
    }
}
