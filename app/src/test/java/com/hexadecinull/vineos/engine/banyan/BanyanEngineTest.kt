package com.hexadecinull.vineos.engine.banyan

import com.hexadecinull.vineos.data.models.GuestOsType
import com.hexadecinull.vineos.data.models.RuntimeLayerCatalog
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class BanyanEngineTest {
    @Test
    fun legacyQemuArgsUsePcI440fx52CoreduoStdVgaAndDirectBoot() {
        val args = BanyanSession.buildQemuArgs(
            qemuBin = "/lib/libqemu_system_i386.so",
            imageFile = File("/data/android-4.4.iso"),
            biosDir = File("/data/qemu-bios"),
            ramMb = 1024,
            cpuCores = 2,
            isLegacy = true,
            directBoot = IsoKernelExtractor.KernelPair(
                kernel = File("/data/boot/kernel"),
                initrd = File("/data/boot/initrd.img"),
            ),
        )
        assertTrue(args.contains("pc-i440fx-5.2"))
        assertTrue(args.contains("coreduo"))
        assertTrue(args.contains("std"))
        assertTrue(args.contains("-kernel"))
        assertTrue(args.contains("-initrd"))
        assertTrue(args.contains("-netdev"))
        assertTrue(args.any { it.contains("e1000,netdev=n0,romfile=") })
        assertTrue(args.contains(BanyanSession.LEGACY_ANDROID_APPEND))
        assertTrue(BanyanSession.LEGACY_ANDROID_APPEND.contains("pci=nocrs"))
        assertTrue(BanyanSession.LEGACY_ANDROID_APPEND.contains("pci=realloc=off"))
        assertFalse(args.contains("-boot"))
    }

    @Test
    fun rawDiskImageSpecifiesFormatRaw() {
        val args = BanyanSession.buildQemuArgs(
            qemuBin = "/lib/libqemu_system_i386.so",
            imageFile = File("/data/system.img"),
            biosDir = null,
            ramMb = 1024,
            cpuCores = 2,
            isLegacy = true,
        )
        assertTrue(args.any { it.contains("format=raw") && it.contains("if=virtio") })
    }

    @Test
    fun gpuTierAndTranslationEnvRouteProperly() {
        assertEquals("adreno_turnip", BanyanSession.selectGpuTier("Adreno (TM) 750"))
        assertEquals("mali_zink", BanyanSession.selectGpuTier("Mali-G615 MC2"))
        assertEquals("software_llvmpipe", BanyanSession.selectGpuTier(""))

        val maliEnv = BanyanSession.buildTranslationEnv("/h", "/t", "/w", "Mali-G615 MC2", isSteam = true)
        assertEquals("zink", maliEnv["GALLIUM_DRIVER"])
        assertEquals("1", maliEnv["FEX_MULTIBLOCK"])
        assertEquals("1", maliEnv["PROTON_USE_DXVK"])

        val adrenoEnv = BanyanSession.buildTranslationEnv("/h", "/t", "/w", "Adreno 750", isSteam = false)
        assertEquals("noconform", adrenoEnv["TU_DEBUG"])
        assertFalse(adrenoEnv.containsKey("STEAM_RUNTIME"))
    }

    @Test
    fun runtimeLayersAreScopedToAndroid4Arm32Focus() {
        val legacy = RuntimeLayerCatalog.layersFor(GuestOsType.ANDROID_LEGACY, hostSupports32Bit = false).map { it.id }
        assertEquals(listOf("dynarmic-a32"), legacy)

        val a64 = RuntimeLayerCatalog.layersFor(GuestOsType.ANDROID, hostSupports32Bit = false).map { it.id }
        assertEquals(listOf("qemu-arm-user"), a64)
        assertTrue(RuntimeLayerCatalog.layersFor(GuestOsType.ANDROID, hostSupports32Bit = true).isEmpty())
    }

    @Test
    fun isoDirectoryParserReadsVersionedNames() {
        val dir = ByteArray(2048)
        fun writeEntry(offset: Int, name: String, lba: Int, size: Int): Int {
            val raw = name.toByteArray(Charsets.US_ASCII)
            val recLen = 33 + raw.size + (if (raw.size % 2 == 0) 1 else 0)
            dir[offset] = recLen.toByte()
            val buf = ByteBuffer.wrap(dir).order(ByteOrder.LITTLE_ENDIAN)
            buf.putInt(offset + 2, lba)
            buf.putInt(offset + 10, size)
            dir[offset + 25] = 0
            dir[offset + 32] = raw.size.toByte()
            System.arraycopy(raw, 0, dir, offset + 33, raw.size)
            return offset + recLen
        }
        val next = writeEntry(0, "KERNEL.;1", 100, 4096)
        writeEntry(next, "INITRD.IMG;1", 200, 8192)
        val parsed = IsoKernelExtractor.parseDirectory(dir)
        assertEquals(100L to 4096L, parsed["kernel"])
        assertEquals(200L to 8192L, parsed["initrd.img"])
    }

    @Test
    fun tileSha256MatchesKnownDigest() {
        val tmp = File.createTempFile("banyan-sha", ".bin")
        try {
            tmp.writeBytes("banyan".toByteArray())
            assertEquals("1a0b34673fb26f9fe3ccba88b704cdbe18f279a54c65f38637da6ccb4eca3a28", TileManager.sha256(tmp))
        } finally {
            tmp.delete()
        }
    }
}
