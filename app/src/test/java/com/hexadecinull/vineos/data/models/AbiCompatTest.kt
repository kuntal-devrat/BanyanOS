package com.hexadecinull.vineos.data.models

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class AbiCompatTest {
    private class Host(val name: String, val abis: List<String>, val native32: Boolean)

    private val arm64With32 = Host("arm64 with AArch32", listOf("arm64-v8a", "armeabi-v7a", "armeabi"), true)
    private val arm64Without32 = Host("arm64 without AArch32", listOf("arm64-v8a", "armeabi-v7a", "armeabi"), false)
    private val x8664 = Host("x86-64", listOf("x86_64", "x86"), true)
    private val arm32Only = Host("armeabi-v7a only", listOf("armeabi-v7a", "armeabi"), true)
    private val x86Only = Host("x86 only", listOf("x86"), true)
    private val hosts = listOf(arm64With32, arm64Without32, x8664, arm32Only, x86Only)

    private val n = AbiRoute.NATIVE
    private val c = AbiRoute.COMPAT32
    private val b = AbiRoute.BRIDGE
    private val u = AbiRoute.UNAVAILABLE

    private val table = mapOf(
        AbiCompat.ARM64_V8A to listOf(n, n, b, b, b),
        AbiCompat.ARMEABI_V7A to listOf(c, b, b, n, b),
        AbiCompat.ARMEABI to listOf(c, b, b, n, b),
        AbiCompat.X86_64 to listOf(b, b, n, b, b),
        AbiCompat.X86 to listOf(b, b, c, b, n),
    )

    private fun rom(abis: List<String>, native: List<String> = emptyList(), bridge: List<String> = emptyList()) = ROMImage(
        id = "test-rom",
        displayName = "Test ROM",
        androidVersion = "14",
        apiLevel = 34,
        description = "",
        downloadUrl = "https://example.com/test.vrom",
        sha256 = "0".repeat(64),
        sizeBytes = 1_000_000L,
        supportedAbis = abis,
        has32BitSupport = true,
        releaseDate = "2026-01-01",
        abiNative = native,
        bridgeIsas = bridge,
    )

    private fun plan(abis: List<String>, host: Host, native: List<String> = emptyList(), bridge: List<String> = emptyList()) =
        AbiCompat.plan(abis, native, bridge, host.abis, host.native32)

    @Test
    fun `every cell of the table holds for a ROM with the bridge for every ISA`() {
        val wrong = ArrayList<String>()
        for ((abi, routes) in table) {
            hosts.forEachIndexed { i, host ->
                val got = plan(listOf(abi), host, bridge = AbiCompat.ALL_ISAS).routeOf(abi)
                if (got != routes[i]) wrong += "$abi on ${host.name}: expected ${routes[i]} but was $got"
            }
        }
        assertThat(wrong).isEmpty()
    }

    @Test
    fun `without a bridge every bridge cell becomes unavailable`() {
        val wrong = ArrayList<String>()
        for ((abi, routes) in table) {
            hosts.forEachIndexed { i, host ->
                val want = if (routes[i] == AbiRoute.BRIDGE) AbiRoute.UNAVAILABLE else routes[i]
                val got = plan(listOf(abi), host).routeOf(abi)
                if (got != want) wrong += "$abi on ${host.name}: expected $want but was $got"
            }
        }
        assertThat(wrong).isEmpty()
    }

    @Test
    fun `a 32 bit phone translates 64 bit code only when the bridge lists it`() {
        for (host in listOf(arm32Only, x86Only)) {
            val without = plan(listOf("arm64-v8a", "x86_64"), host)
            assertThat(without.blocked.map { it.abi }).containsExactly("arm64-v8a", "x86_64")
            val with = plan(listOf("arm64-v8a", "x86_64"), host, bridge = listOf("arm64", "x86_64"))
            assertThat(with.routeOf("arm64-v8a")).isEqualTo(AbiRoute.BRIDGE)
            assertThat(with.routeOf("x86_64")).isEqualTo(AbiRoute.BRIDGE)
            assertThat(with.verdicts.first().reason).contains("4 GiB")
        }
    }

    @Test
    fun `armeabi is native or compat wherever armeabi-v7a is`() {
        for (host in hosts) {
            val p = plan(listOf("armeabi-v7a", "armeabi"), host)
            val v7a = p.routeOf("armeabi-v7a")
            if (v7a == AbiRoute.NATIVE || v7a == AbiRoute.COMPAT32) assertThat(p.routeOf("armeabi")).isEqualTo(v7a)
        }
    }

    @Test
    fun `a bridge only covers the ISAs it lists`() {
        val p = plan(listOf("x86_64", "x86", "armeabi-v7a"), arm64Without32, bridge = listOf("x86_64", "arm"))
        assertThat(p.routeOf("x86_64")).isEqualTo(AbiRoute.BRIDGE)
        assertThat(p.routeOf("armeabi-v7a")).isEqualTo(AbiRoute.BRIDGE)
        assertThat(p.routeOf("x86")).isEqualTo(AbiRoute.UNAVAILABLE)
        assertThat(p.verdicts.first { it.abi == "x86" }.reason).contains("does not translate")
    }

    @Test
    fun `the 32 bit mode needs the ROM to ship 32 bit libraries`() {
        val abis = listOf("arm64-v8a", "armeabi-v7a", "armeabi")
        val without = plan(abis, arm64With32, native = listOf("arm64-v8a"))
        assertThat(without.routeOf("armeabi-v7a")).isEqualTo(AbiRoute.UNAVAILABLE)
        assertThat(without.verdicts.first { it.abi == "armeabi" }.reason).contains("no 32 bit ARM libraries")
        val bridged = plan(abis, arm64With32, native = listOf("arm64-v8a"), bridge = listOf("arm"))
        assertThat(bridged.routeOf("armeabi-v7a")).isEqualTo(AbiRoute.BRIDGE)
        val shipped = plan(abis, arm64With32, native = listOf("arm64-v8a", "armeabi-v7a"))
        assertThat(shipped.routeOf("armeabi-v7a")).isEqualTo(AbiRoute.COMPAT32)
        assertThat(shipped.routeOf("armeabi")).isEqualTo(AbiRoute.COMPAT32)
    }

    @Test
    fun `a ROM with 32 bit libraries and a bridge uses each where it fits`() {
        val abis = listOf("arm64-v8a", "armeabi-v7a")
        val native = listOf("arm64-v8a", "armeabi-v7a")
        assertThat(plan(abis, arm64With32, native, listOf("arm")).routeOf("armeabi-v7a")).isEqualTo(AbiRoute.COMPAT32)
        assertThat(plan(abis, arm64Without32, native, listOf("arm")).routeOf("armeabi-v7a")).isEqualTo(AbiRoute.BRIDGE)
    }

    @Test
    fun `bridge ISAs map from the five ABIs`() {
        assertThat(AbiCompat.isaOf("arm64-v8a")).isEqualTo("arm64")
        assertThat(AbiCompat.isaOf("armeabi-v7a")).isEqualTo("arm")
        assertThat(AbiCompat.isaOf("armeabi")).isEqualTo("arm")
        assertThat(AbiCompat.isaOf("x86_64")).isEqualTo("x86_64")
        assertThat(AbiCompat.isaOf("x86")).isEqualTo("x86")
        assertThat(AbiCompat.isaOf("mips")).isNull()
    }

    @Test
    fun `reasons are plain and carry no em dash`() {
        val p = plan(AbiCompat.ALL_ABIS, arm64Without32, bridge = listOf("arm"))
        assertThat(p.verdicts.first { it.abi == "armeabi-v7a" }.reason)
            .isEqualTo("This phone cannot run 32 bit ARM code. The ROM's bridge translates it, which is slower.")
        assertThat(p.verdicts.first { it.abi == "x86" }.reason)
            .isEqualTo("This phone cannot run 32 bit x86 code and the ROM's bridge does not translate it.")
        for (host in hosts) {
            for (isas in listOf(emptyList<String>(), AbiCompat.ALL_ISAS)) {
                plan(AbiCompat.ALL_ABIS + "mips", host, bridge = isas).verdicts.forEach {
                    assertThat(it.reason).isNotEmpty()
                    assertThat(it.reason.any { ch -> ch.code == 0x2014 }).isFalse()
                }
            }
        }
    }

    @Test
    fun `unknown ABIs are unavailable and duplicates are listed once`() {
        val p = plan(listOf("mips", "arm64-v8a", "arm64-v8a"), arm64With32, bridge = AbiCompat.ALL_ISAS)
        assertThat(p.verdicts.map { it.abi }).containsExactly("mips", "arm64-v8a").inOrder()
        assertThat(p.routeOf("mips")).isEqualTo(AbiRoute.UNAVAILABLE)
        assertThat(p.routeOf("not-listed")).isEqualTo(AbiRoute.UNAVAILABLE)
    }

    @Test
    fun `an unknown or empty host gives no route`() {
        assertThat(
            AbiCompat.plan(listOf("arm64-v8a"), emptyList(), AbiCompat.ALL_ISAS, emptyList(), true).routeOf("arm64-v8a")
        ).isEqualTo(AbiRoute.UNAVAILABLE)
        assertThat(
            AbiCompat.plan(listOf("arm64-v8a"), emptyList(), AbiCompat.ALL_ISAS, listOf("mips"), true).routeOf("arm64-v8a")
        ).isEqualTo(AbiRoute.UNAVAILABLE)
        assertThat(AbiCompat.plan(emptyList(), emptyList(), emptyList(), listOf("arm64-v8a"), true).verdicts).isEmpty()
    }

    @Test
    fun `only the primary host ABI counts`() {
        val secondary = AbiCompat.plan(listOf("arm64-v8a"), emptyList(), emptyList(), listOf("x86_64", "arm64-v8a"), true)
        assertThat(secondary.routeOf("arm64-v8a")).isEqualTo(AbiRoute.UNAVAILABLE)
        val bridged = AbiCompat.plan(listOf("arm64-v8a"), emptyList(), listOf("arm64"), listOf("x86_64", "arm64-v8a"), true)
        assertThat(bridged.routeOf("arm64-v8a")).isEqualTo(AbiRoute.BRIDGE)
    }

    @Test
    fun `best and usesBridge follow the verdicts`() {
        val mixed = plan(listOf("arm64-v8a", "x86_64"), arm64With32, bridge = listOf("x86_64"))
        assertThat(mixed.best).isEqualTo(AbiRoute.NATIVE)
        assertThat(mixed.usesBridge).isTrue()
        assertThat(mixed.usable).containsExactly("arm64-v8a", "x86_64").inOrder()
        assertThat(mixed.blocked).isEmpty()
        val bridgeOnly = plan(listOf("x86_64"), arm64With32, bridge = listOf("x86_64"))
        assertThat(bridgeOnly.best).isEqualTo(AbiRoute.BRIDGE)
        val compat = plan(listOf("armeabi-v7a", "x86_64"), arm64With32)
        assertThat(compat.best).isEqualTo(AbiRoute.COMPAT32)
        assertThat(compat.usesBridge).isFalse()
        assertThat(compat.blocked.map { it.abi }).containsExactly("x86_64")
        val none = plan(listOf("x86_64"), arm64With32)
        assertThat(none.best).isEqualTo(AbiRoute.UNAVAILABLE)
        assertThat(AbiPlan(emptyList()).best).isEqualTo(AbiRoute.UNAVAILABLE)
        assertThat(AbiPlan(emptyList()).usesBridge).isFalse()
    }

    @Test
    fun `the system runs only when an own ABI needs no translation`() {
        assertThat(plan(listOf("arm64-v8a", "x86_64"), arm64With32, bridge = listOf("x86_64")).systemRuns).isTrue()
        assertThat(plan(listOf("x86_64"), arm64With32, bridge = listOf("x86_64")).systemRuns).isFalse()
        assertThat(plan(listOf("armeabi-v7a"), arm64Without32, bridge = listOf("arm")).systemRuns).isFalse()
        assertThat(plan(listOf("armeabi-v7a"), arm64With32).systemRuns).isTrue()
    }

    @Test
    fun `hostCanRun keeps its old shape and reports the 32 bit mode`() {
        assertThat(AbiCompat.hostCanRun("arm64-v8a", listOf("arm64-v8a"))).isEqualTo(AbiCompat.RunMode.NATIVE)
        assertThat(AbiCompat.hostCanRun("armeabi-v7a", listOf("arm64-v8a"))).isEqualTo(AbiCompat.RunMode.COMPAT32)
        assertThat(AbiCompat.hostCanRun("armeabi-v7a", listOf("arm64-v8a"), native32 = false)).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
        assertThat(
            AbiCompat.hostCanRun("armeabi-v7a", listOf("arm64-v8a"), false, bridgeIsas = listOf("arm"))
        ).isEqualTo(AbiCompat.RunMode.BRIDGE)
        assertThat(AbiCompat.hostCanRun("x86_64", listOf("arm64-v8a"))).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
        assertThat(AbiCompat.hostCanRun("x86", listOf("x86_64"))).isEqualTo(AbiCompat.RunMode.COMPAT32)
        assertThat(AbiCompat.hostCanRun("x86", listOf("x86"))).isEqualTo(AbiCompat.RunMode.NATIVE)
        assertThat(AbiCompat.hostCanRun("armeabi", listOf("armeabi"))).isEqualTo(AbiCompat.RunMode.NATIVE)
        assertThat(AbiCompat.hostCanRun("armeabi-v7a", listOf("armeabi"))).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
        assertThat(AbiCompat.hostCanRun("arm64-v8a", emptyList())).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
    }

    @Test
    fun `RunMode is ordered best to worst`() {
        assertThat(AbiCompat.RunMode.entries.map { it.name })
            .containsExactly("NATIVE", "COMPAT32", "BRIDGE", "UNAVAILABLE").inOrder()
    }

    @Test
    fun `romRunMode picks the best mode over the ABIs`() {
        val host = listOf("arm64-v8a")
        assertThat(AbiCompat.romRunMode(rom(listOf("arm64-v8a", "x86_64")), host)).isEqualTo(AbiCompat.RunMode.NATIVE)
        assertThat(AbiCompat.romRunMode(rom(listOf("x86_64", "arm64-v8a")), host)).isEqualTo(AbiCompat.RunMode.NATIVE)
        assertThat(AbiCompat.romRunMode(rom(listOf("armeabi-v7a")), host)).isEqualTo(AbiCompat.RunMode.COMPAT32)
        assertThat(AbiCompat.romRunMode(rom(listOf("armeabi-v7a")), host, native32 = false)).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
        assertThat(AbiCompat.romRunMode(rom(listOf("x86_64", "x86")), host)).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
        assertThat(AbiCompat.romRunMode(rom(emptyList()), host)).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
    }

    @Test
    fun `romRunMode reads the native list and the bridge from the ROM`() {
        val host = listOf("arm64-v8a")
        val withBridge = rom(listOf("arm64-v8a", "x86_64"), native = listOf("arm64-v8a"), bridge = listOf("x86_64"))
        assertThat(AbiCompat.romRunMode(withBridge, host)).isEqualTo(AbiCompat.RunMode.NATIVE)
        assertThat(AbiCompat.planFor(withBridge, host, true).routeOf("x86_64")).isEqualTo(AbiRoute.BRIDGE)
        val foreignSystem = rom(listOf("x86_64"), bridge = listOf("x86_64"))
        assertThat(AbiCompat.romRunMode(foreignSystem, host)).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
        val override = AbiCompat.romRunMode(rom(listOf("arm64-v8a", "armeabi-v7a")), host, native32 = false, native = listOf("arm64-v8a"))
        assertThat(override).isEqualTo(AbiCompat.RunMode.NATIVE)
    }

    @Test
    fun `a 32 bit only ROM is unavailable on a chip without AArch32 even with a bridge`() {
        val arm32Rom = rom(listOf("armeabi-v7a"), bridge = listOf("arm"))
        assertThat(AbiCompat.romRunMode(arm32Rom, listOf("arm64-v8a"), native32 = false)).isEqualTo(AbiCompat.RunMode.UNAVAILABLE)
        assertThat(AbiCompat.romRunMode(arm32Rom, listOf("arm64-v8a"), native32 = true)).isEqualTo(AbiCompat.RunMode.COMPAT32)
        assertThat(AbiCompat.romRunMode(arm32Rom, listOf("armeabi-v7a"), native32 = false)).isEqualTo(AbiCompat.RunMode.NATIVE)
    }

    @Test
    fun `a ROM with a 64 bit build stays native without 32 bit support`() {
        val both = rom(listOf("arm64-v8a", "armeabi-v7a"))
        assertThat(AbiCompat.romRunMode(both, listOf("arm64-v8a"), native32 = false)).isEqualTo(AbiCompat.RunMode.NATIVE)
    }

    @Test
    fun `the ABI and ISA lists hold exactly the known names`() {
        assertThat(AbiCompat.ALL_ABIS).containsExactly("arm64-v8a", "armeabi-v7a", "armeabi", "x86_64", "x86")
        assertThat(AbiCompat.ALL_ISAS).containsExactly("arm64", "arm", "x86_64", "x86")
    }
}
