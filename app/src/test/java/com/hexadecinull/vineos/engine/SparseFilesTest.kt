package com.hexadecinull.vineos.engine

import com.google.common.truth.Truth.assertThat
import java.io.File
import java.io.RandomAccessFile
import org.junit.Test

class SparseFilesTest {
    private fun temp(): File = File.createTempFile("vine-sparse", ".d").also {
        it.delete()
        it.mkdirs()
    }

    @Test
    fun `ensureSize creates a file of the requested length and never shrinks one`() {
        val dir = temp()
        val file = File(dir, "userdata.img")
        SparseFiles.ensureSize(file, 8L * 1024 * 1024)
        assertThat(file.length()).isEqualTo(8L * 1024 * 1024)
        SparseFiles.ensureSize(file, 1024)
        assertThat(file.length()).isEqualTo(8L * 1024 * 1024)
        SparseFiles.ensureSize(file, 16L * 1024 * 1024)
        assertThat(file.length()).isEqualTo(16L * 1024 * 1024)
        dir.deleteRecursively()
    }

    @Test
    fun `copy keeps the content and the length`() {
        val dir = temp()
        val from = File(dir, "a.img")
        RandomAccessFile(from, "rw").use {
            it.setLength(5L * 1024 * 1024 + 123)
            it.seek(10)
            it.write(byteArrayOf(1, 2, 3))
            it.seek(4L * 1024 * 1024 + 7)
            it.write(byteArrayOf(9, 8, 7))
        }
        val to = File(dir, "sub/b.img")
        SparseFiles.copy(from, to)
        assertThat(to.length()).isEqualTo(from.length())
        assertThat(to.readBytes().contentEquals(from.readBytes())).isTrue()
        assertThat(File(dir, "sub/b.img.part").exists()).isFalse()
        dir.deleteRecursively()
    }

    @Test
    fun `copy replaces an existing target`() {
        val dir = temp()
        val from = File(dir, "a.img").also { it.writeBytes(ByteArray(2048) { 5 }) }
        val to = File(dir, "b.img").also { it.writeBytes(ByteArray(10) { 1 }) }
        SparseFiles.copy(from, to)
        assertThat(to.readBytes().contentEquals(from.readBytes())).isTrue()
        dir.deleteRecursively()
    }

    @Test
    fun `isZero looks only at the given length`() {
        val buffer = ByteArray(8)
        buffer[7] = 1
        assertThat(SparseFiles.isZero(buffer, 7)).isTrue()
        assertThat(SparseFiles.isZero(buffer, 8)).isFalse()
    }
}
