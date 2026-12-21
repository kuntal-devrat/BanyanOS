package com.hexadecinull.vineos.engine

import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

/** Disk image helpers that keep files sparse, so a 16 GB userdata image costs only what the guest wrote. */
object SparseFiles {
    private const val CHUNK = 1024 * 1024

    /** Creates an empty image of [sizeBytes], or grows a smaller one. A bigger existing image is never cut. */
    fun ensureSize(file: File, sizeBytes: Long) {
        file.parentFile?.mkdirs()
        RandomAccessFile(file, "rw").use { if (it.length() < sizeBytes) it.setLength(sizeBytes) }
    }

    /** Copies [from] to [to] without writing the all zero chunks, so the copy stays sparse too. Writes a temp file, then renames. */
    fun copy(from: File, to: File, onProgress: (Long, Long) -> Unit = { _, _ -> }) {
        to.parentFile?.mkdirs()
        val tmp = File(to.path + ".part")
        try {
            RandomAccessFile(from, "r").use { input ->
                RandomAccessFile(tmp, "rw").use { output ->
                    val total = input.length()
                    output.setLength(0)
                    output.setLength(total)
                    val buffer = ByteArray(CHUNK)
                    var position = 0L
                    while (position < total) {
                        val read = input.read(buffer)
                        if (read < 0) throw IOException("The image ended early")
                        if (!isZero(buffer, read)) {
                            output.seek(position)
                            output.write(buffer, 0, read)
                        }
                        position += read
                        onProgress(position, total)
                    }
                }
            }
            if (to.exists() && !to.delete()) throw IOException("Could not replace ${to.name}")
            if (!tmp.renameTo(to)) throw IOException("Could not finish writing ${to.name}")
        } finally {
            if (tmp.exists()) tmp.delete()
        }
    }

    fun isZero(buffer: ByteArray, length: Int): Boolean {
        for (i in 0 until length) if (buffer[i].toInt() != 0) return false
        return true
    }
}
