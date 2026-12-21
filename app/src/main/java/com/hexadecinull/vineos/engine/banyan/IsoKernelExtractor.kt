package com.hexadecinull.vineos.engine.banyan

import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Minimal ISO9660 reader that extracts `/kernel` and `/initrd.img` once for direct boot of legacy Android-x86 ISOs. */
object IsoKernelExtractor {
    private const val SECTOR_SIZE = 2048
    private const val PVD_OFFSET = 16L * SECTOR_SIZE
    private const val ROOT_RECORD_OFFSET = 156

    data class KernelPair(val kernel: File, val initrd: File)

    fun extractIfAndroidX86(isoFile: File, outDir: File): KernelPair? = runCatching {
        if (!isoFile.isFile || isoFile.length() < PVD_OFFSET + SECTOR_SIZE) return@runCatching null
        val kernelOut = File(outDir, "kernel")
        val initrdOut = File(outDir, "initrd.img")
        if (kernelOut.isFile && kernelOut.length() > 0L && initrdOut.isFile && initrdOut.length() > 0L) {
            return@runCatching KernelPair(kernelOut, initrdOut)
        }

        RandomAccessFile(isoFile, "r").use { raf ->
            val pvd = ByteArray(SECTOR_SIZE)
            raf.seek(PVD_OFFSET)
            raf.readFully(pvd)
            if (pvd[0].toInt() != 1 || String(pvd, 1, 5, Charsets.US_ASCII) != "CD001") return@runCatching null

            val rootBuf = ByteBuffer.wrap(pvd).order(ByteOrder.LITTLE_ENDIAN)
            val rootLba = rootBuf.getInt(ROOT_RECORD_OFFSET + 2).toLong() and 0xFFFF_FFFFL
            val rootSize = rootBuf.getInt(ROOT_RECORD_OFFSET + 10).toLong() and 0xFFFF_FFFFL
            if (rootSize <= 0L || rootSize > 4L * 1024L * 1024L) return@runCatching null

            val dirBytes = ByteArray(rootSize.toInt())
            raf.seek(rootLba * SECTOR_SIZE)
            raf.readFully(dirBytes)

            val entries = parseDirectory(dirBytes)
            val kernelEntry = entries["kernel"] ?: return@runCatching null
            val initrdEntry = entries["initrd.img"] ?: return@runCatching null

            outDir.mkdirs()
            copyExtent(raf, kernelEntry.first, kernelEntry.second, kernelOut)
            copyExtent(raf, initrdEntry.first, initrdEntry.second, initrdOut)
            KernelPair(kernelOut, initrdOut)
        }
    }.getOrNull()

    /** Parses an ISO9660 directory extent into lowercase name -> (lba, sizeBytes). */
    internal fun parseDirectory(dirBytes: ByteArray): Map<String, Pair<Long, Long>> {
        val result = mutableMapOf<String, Pair<Long, Long>>()
        var off = 0
        while (off < dirBytes.size) {
            val recLen = dirBytes[off].toInt() and 0xFF
            if (recLen == 0) {
                val nextSector = ((off / SECTOR_SIZE) + 1) * SECTOR_SIZE
                if (nextSector <= off) break
                off = nextSector
                continue
            }
            if (off + recLen > dirBytes.size || recLen < 33) break
            val buf = ByteBuffer.wrap(dirBytes).order(ByteOrder.LITTLE_ENDIAN)
            val flags = dirBytes[off + 25].toInt() and 0xFF
            val nameLen = dirBytes[off + 32].toInt() and 0xFF
            if (nameLen > 0 && off + 33 + nameLen <= off + recLen && (flags and 0x02) == 0) {
                val rawName = String(dirBytes, off + 33, nameLen, Charsets.US_ASCII)
                val cleanName = rawName.substringBefore(';').trimEnd('.').lowercase()
                val lba = buf.getInt(off + 2).toLong() and 0xFFFF_FFFFL
                val size = buf.getInt(off + 10).toLong() and 0xFFFF_FFFFL
                if (cleanName.isNotEmpty()) result[cleanName] = lba to size
            }
            off += recLen
        }
        return result
    }

    private fun copyExtent(raf: RandomAccessFile, lba: Long, size: Long, dest: File) {
        raf.seek(lba * SECTOR_SIZE)
        var remaining = size
        val buffer = ByteArray(64 * 1024)
        dest.outputStream().buffered().use { out ->
            while (remaining > 0L) {
                val toRead = minOf(remaining, buffer.size.toLong()).toInt()
                val read = raf.read(buffer, 0, toRead)
                if (read <= 0) break
                out.write(buffer, 0, read)
                remaining -= read
            }
        }
    }
}
