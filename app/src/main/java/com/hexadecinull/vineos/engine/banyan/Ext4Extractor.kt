package com.hexadecinull.vineos.engine.banyan

import android.system.Os
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.ZipFile

/**
 * Pure-Kotlin read-only ext4 extractor for Android system.img archives (zero root, zero debugfs).
 * Supports 4 KiB blocks, ext4 extent trees, directories, regular files, and symlinks.
 */
object Ext4Extractor {
    private const val SUPERBLOCK_OFFSET = 1024L
    private const val EXT4_MAGIC = 0xEF53
    private const val EXT4_EXTENTS_FL = 0x00080000
    private const val EXTENT_MAGIC = 0xF30A
    private const val ROOT_INODE = 2
    private const val S_IFMT = 0xF000
    private const val S_IFDIR = 0x4000
    private const val S_IFREG = 0x8000
    private const val S_IFLNK = 0xA000

    /** Extracts `system.img` from a Google KitKat SDK `.zip`, unpacks it into `<rootfsDir>/system/`, and removes temp files. */
    fun extractSystemFromZip(
        zipFile: File,
        rootfsDir: File,
        onProgress: (Float, String) -> Unit = { _, _ -> },
    ) {
        val systemOut = File(rootfsDir, "system")
        val marker = File(systemOut, "build.prop")
        if (marker.isFile && (File(systemOut, "bin/mksh").isFile || File(systemOut, "bin/sh").isFile)) {
            ensureDevNodes(rootfsDir)
            onProgress(1f, "Rootfs ready")
            return
        }
        val tmpImg = File(rootfsDir.parentFile ?: rootfsDir, "system.img.tmp")
        try {
            onProgress(0.1f, "Extracting system.img from ${zipFile.name}")
            ZipFile(zipFile).use { zf ->
                val entry = zf.entries().asSequence().firstOrNull {
                    !it.isDirectory && (it.name == "system.img" || it.name.endsWith("/system.img"))
                } ?: throw IOException("No system.img found inside ${zipFile.name}")
                zf.getInputStream(entry).use { inp ->
                    tmpImg.outputStream().buffered(256 * 1024).use { out ->
                        inp.copyTo(out, 256 * 1024)
                    }
                }
            }
            onProgress(0.45f, "Unpacking Android rootfs")
            systemOut.deleteRecursively()
            systemOut.mkdirs()
            extractImage(tmpImg, systemOut) { frac ->
                onProgress(0.45f + frac * 0.50f, "Unpacking Android rootfs")
            }
            ensureDevNodes(rootfsDir)
            onProgress(1f, "Rootfs ready")
        } finally {
            tmpImg.delete()
        }
    }

    fun ensureDevNodes(rootfsDir: File) {
        File(rootfsDir, "dev/log").mkdirs()
        for (name in listOf("main", "events", "radio", "system")) {
            val f = File(rootfsDir, "dev/log/$name")
            if (!f.exists()) f.createNewFile()
        }
        for (dir in listOf(
            "data", "data/dalvik-cache", "data/dalvik-cache/arm", "data/dalvik-cache/arm64",
            "data/system", "data/system/inputmethod", "data/misc", "data/misc/wifi", "data/misc/user",
            "data/anr", "dev/input", "cache", "tmp", "proc", "sys", "vendor/lib",
            "sdcard", "mnt/asec", "mnt/obb", "storage",
        )) {
            File(rootfsDir, dir).mkdirs()
        }
    }

    /** Extracts a raw ext4 image into [outDir]. */
    fun extractImage(
        imageFile: File,
        outDir: File,
        chmodFn: (String, Int) -> Unit = { path, mode ->
            runCatching { Os.chmod(path, mode) }.onFailure { File(path).setExecutable((mode and 0b001_001_001) != 0, false) }
        },
        symlinkFn: (String, String) -> Unit = { target, link ->
            runCatching {
                File(link).delete()
                Os.symlink(target, link)
            }
        },
        onFraction: (Float) -> Unit = {},
    ) {
        RandomAccessFile(imageFile, "r").use { raf ->
            val reader = Reader(raf)
            reader.extractDir(ROOT_INODE, outDir, chmodFn, symlinkFn, onFraction)
        }
    }

    private class Reader(private val raf: RandomAccessFile) {
        private val sb = ByteArray(1024).also {
            raf.seek(SUPERBLOCK_OFFSET)
            raf.readFully(it)
        }
        private val sbBuf = ByteBuffer.wrap(sb).order(ByteOrder.LITTLE_ENDIAN)
        private val magic = sbBuf.getShort(0x38).toInt() and 0xFFFF
        private val blockSize = 1024 shl sbBuf.getInt(0x18)
        private val inodesPerGroup = sbBuf.getInt(0x28)
        private val inodeSize = (sbBuf.getShort(0x58).toInt() and 0xFFFF).let { if (it == 0) 128 else it }
        private val featureIncompat = sbBuf.getInt(0x60)
        private val is64Bit = (featureIncompat and 0x80) != 0
        private val descSize = if (is64Bit) (sbBuf.getShort(0xFE).toInt() and 0xFFFF).coerceAtLeast(32) else 32
        private val firstDataBlock = sbBuf.getInt(0x14)
        private val bgdtOffset = (firstDataBlock + 1L) * blockSize.toLong()
        private val groupInodeTableCache = HashMap<Int, Long>()
        private var visitedDirs = 0

        init {
            if (magic != EXT4_MAGIC) throw IOException("Not a valid ext4 image (magic=0x${magic.toString(16)})")
        }

        private fun inodeTableOffset(group: Int): Long = groupInodeTableCache.getOrPut(group) {
            val gd = ByteArray(descSize)
            raf.seek(bgdtOffset + group.toLong() * descSize)
            raf.readFully(gd)
            val b = ByteBuffer.wrap(gd).order(ByteOrder.LITTLE_ENDIAN)
            val lo = b.getInt(8).toLong() and 0xFFFFFFFFL
            val hi = if (is64Bit && descSize >= 44) b.getInt(40).toLong() and 0xFFFFFFFFL else 0L
            ((hi shl 32) or lo) * blockSize.toLong()
        }

        private fun readInode(ino: Int): ByteArray {
            val group = (ino - 1) / inodesPerGroup
            val index = (ino - 1) % inodesPerGroup
            val off = inodeTableOffset(group) + index.toLong() * inodeSize
            val raw = ByteArray(inodeSize)
            raf.seek(off)
            raf.readFully(raw)
            return raw
        }

        private data class Extent(val logicalBlock: Long, val len: Int, val physicalBlock: Long)

        private fun collectExtents(nodeBytes: ByteArray, out: MutableList<Extent>) {
            val b = ByteBuffer.wrap(nodeBytes).order(ByteOrder.LITTLE_ENDIAN)
            val ehMagic = b.getShort(0).toInt() and 0xFFFF
            if (ehMagic != EXTENT_MAGIC) return
            val entries = b.getShort(2).toInt() and 0xFFFF
            val depth = b.getShort(6).toInt() and 0xFFFF
            if (depth == 0) {
                for (i in 0 until entries) {
                    val off = 12 + i * 12
                    val eeBlock = b.getInt(off).toLong() and 0xFFFFFFFFL
                    val rawLen = b.getShort(off + 4).toInt() and 0xFFFF
                    val eeLen = if (rawLen > 32768) rawLen - 32768 else rawLen
                    val startHi = b.getShort(off + 6).toLong() and 0xFFFFL
                    val startLo = b.getInt(off + 8).toLong() and 0xFFFFFFFFL
                    out.add(Extent(eeBlock, eeLen, (startHi shl 32) or startLo))
                }
            } else {
                val child = ByteArray(blockSize)
                for (i in 0 until entries) {
                    val off = 12 + i * 12
                    val leafLo = b.getInt(off + 4).toLong() and 0xFFFFFFFFL
                    val leafHi = b.getShort(off + 8).toLong() and 0xFFFFL
                    raf.seek(((leafHi shl 32) or leafLo) * blockSize.toLong())
                    raf.readFully(child)
                    collectExtents(child, out)
                }
            }
        }

        private fun readInodeSize(inode: ByteArray): Long {
            val b = ByteBuffer.wrap(inode).order(ByteOrder.LITTLE_ENDIAN)
            val lo = b.getInt(0x04).toLong() and 0xFFFFFFFFL
            val mode = b.getShort(0x00).toInt() and 0xFFFF
            val hi = if ((mode and S_IFMT) == S_IFREG) b.getInt(0x6C).toLong() and 0xFFFFFFFFL else 0L
            return (hi shl 32) or lo
        }

        private fun readInodeData(inode: ByteArray): ByteArray {
            val size = readInodeSize(inode).toInt()
            val out = ByteArray(size)
            writeInodeData(inode, size.toLong()) { src, srcOff, len, dstOff ->
                System.arraycopy(src, srcOff, out, dstOff.toInt(), len)
            }
            return out
        }

        private fun writeInodeToFile(inode: ByteArray, dest: File) {
            val size = readInodeSize(inode)
            dest.parentFile?.mkdirs()
            dest.outputStream().buffered(64 * 1024).use { fos ->
                writeInodeData(inode, size) { src, srcOff, len, _ ->
                    fos.write(src, srcOff, len)
                }
            }
        }

        private fun writeInodeData(
            inode: ByteArray,
            totalSize: Long,
            sink: (ByteArray, Int, Int, Long) -> Unit,
        ) {
            if (totalSize <= 0L) return
            val b = ByteBuffer.wrap(inode).order(ByteOrder.LITTLE_ENDIAN)
            val flags = b.getInt(0x20)
            val buf = ByteArray(blockSize)
            if ((flags and EXT4_EXTENTS_FL) != 0) {
                val iBlock = inode.copyOfRange(0x28, 0x28 + 60)
                val extents = mutableListOf<Extent>()
                collectExtents(iBlock, extents)
                extents.sortBy { it.logicalBlock }
                var written = 0L
                val zero = ByteArray(blockSize)
                for (ext in extents) {
                    val logicalStart = ext.logicalBlock * blockSize.toLong()
                    while (written < logicalStart && written < totalSize) {
                        val n = minOf(blockSize.toLong(), minOf(logicalStart - written, totalSize - written)).toInt()
                        sink(zero, 0, n, written)
                        written += n
                    }
                    var phys = ext.physicalBlock
                    for (blk in 0 until ext.len) {
                        if (written >= totalSize) break
                        raf.seek(phys * blockSize.toLong())
                        val n = minOf(blockSize.toLong(), totalSize - written).toInt()
                        raf.readFully(buf, 0, n)
                        sink(buf, 0, n, written)
                        written += n
                        phys++
                    }
                }
                while (written < totalSize) {
                    val n = minOf(blockSize.toLong(), totalSize - written).toInt()
                    sink(zero, 0, n, written)
                    written += n
                }
            } else {
                // Legacy direct blocks (0..11) for small dirs/files
                var written = 0L
                for (i in 0 until 12) {
                    if (written >= totalSize) break
                    val blk = b.getInt(0x28 + i * 4).toLong() and 0xFFFFFFFFL
                    if (blk == 0L) break
                    raf.seek(blk * blockSize.toLong())
                    val n = minOf(blockSize.toLong(), totalSize - written).toInt()
                    raf.readFully(buf, 0, n)
                    sink(buf, 0, n, written)
                    written += n
                }
            }
        }

        fun extractDir(
            dirIno: Int,
            targetDir: File,
            chmodFn: (String, Int) -> Unit,
            symlinkFn: (String, String) -> Unit,
            onFraction: (Float) -> Unit,
        ) {
            targetDir.mkdirs()
            visitedDirs++
            if (visitedDirs % 8 == 0) onFraction((visitedDirs / 80f).coerceIn(0f, 0.99f))
            val inode = readInode(dirIno)
            val data = readInodeData(inode)
            val buf = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN)
            var pos = 0
            while (pos + 8 <= data.size) {
                val childIno = buf.getInt(pos)
                val recLen = buf.getShort(pos + 4).toInt() and 0xFFFF
                val nameLen = data[pos + 6].toInt() and 0xFF
                if (recLen < 8) break
                if (childIno != 0 && nameLen > 0 && pos + 8 + nameLen <= data.size) {
                    val name = String(data, pos + 8, nameLen, Charsets.UTF_8)
                    if (name != "." && name != ".." && name != "lost+found") {
                        val childNode = readInode(childIno)
                        val mode = ByteBuffer.wrap(childNode).order(ByteOrder.LITTLE_ENDIAN).getShort(0).toInt() and 0xFFFF
                        val dest = File(targetDir, name)
                        when (mode and S_IFMT) {
                            S_IFDIR -> extractDir(childIno, dest, chmodFn, symlinkFn, onFraction)
                            S_IFREG -> {
                                writeInodeToFile(childNode, dest)
                                chmodFn(dest.absolutePath, mode and 0x1FF)
                            }
                            S_IFLNK -> {
                                val len = readInodeSize(childNode).toInt()
                                val target = if (len <= 60) {
                                    String(childNode, 0x28, len, Charsets.UTF_8)
                                } else {
                                    String(readInodeData(childNode), Charsets.UTF_8)
                                }
                                symlinkFn(target, dest.absolutePath)
                            }
                        }
                    }
                }
                pos += recLen
            }
        }
    }
}
