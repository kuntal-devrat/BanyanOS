package com.hexadecinull.vineos.data.models

import com.google.common.truth.Truth.assertThat
import com.hexadecinull.vineos.domain.VromManifest
import org.junit.Test

class AbiSpecTest {
    private fun manifest(abi: String, abis: String = """["arm64-v8a","armeabi-v7a","armeabi","x86_64","x86"]""") =
        VromManifest.parse("""{"supportedAbis":$abis,"sha256":{},"abi":$abi}""")

    private val good = """{"native":["arm64-v8a","armeabi-v7a","armeabi"],"bridge":{"provider":"vinex","isas":["x86_64","x86","arm"]}}"""

    @Test
    fun `a full section is read`() {
        val m = manifest(good)
        assertThat(m.abiNative).containsExactly("arm64-v8a", "armeabi-v7a", "armeabi").inOrder()
        assertThat(m.bridgeProvider).isEqualTo("vinex")
        assertThat(m.bridgeIsas).containsExactly("x86_64", "x86", "arm").inOrder()
        assertThat(m.hasBridge).isTrue()
    }

    @Test
    fun `a missing section leaves the defaults`() {
        val m = VromManifest.parse("""{"supportedAbis":["arm64-v8a"],"sha256":{}}""")
        assertThat(m.abiNative).isEmpty()
        assertThat(m.bridgeIsas).isEmpty()
        assertThat(m.bridgeProvider).isNull()
        assertThat(m.hasBridge).isFalse()
    }

    @Test
    fun `the bridge is optional and so is the native list`() {
        val onlyNative = manifest("""{"native":["arm64-v8a"]}""")
        assertThat(onlyNative.abiNative).containsExactly("arm64-v8a")
        assertThat(onlyNative.hasBridge).isFalse()
        val onlyBridge = manifest("""{"bridge":{"provider":"vinex","isas":["x86"]}}""")
        assertThat(onlyBridge.abiNative).isEmpty()
        assertThat(onlyBridge.bridgeIsas).containsExactly("x86")
    }

    @Test
    fun `bad sections are dropped whole`() {
        val bad = listOf(
            """{"native":[]}""",
            """{"native":"arm64-v8a"}""",
            """{"native":["mips"]}""",
            """{"native":["arm64-v8a","arm64-v8a"]}""",
            """{"native":[1]}""",
            """{"native":["arm64-v8a","armeabi-v7a","armeabi","x86_64","x86","arm64-v8a","a","b","c"]}""",
            """{"bridge":"vinex"}""",
            """{"bridge":null}""",
            """{"bridge":{"isas":["x86"]}}""",
            """{"bridge":{"provider":"vinex"}}""",
            """{"bridge":{"provider":"vinex","isas":[]}}""",
            """{"bridge":{"provider":"Vinex","isas":["x86"]}}""",
            """{"bridge":{"provider":"","isas":["x86"]}}""",
            """{"bridge":{"provider":"abcdefghijklmnopq","isas":["x86"]}}""",
            """{"bridge":{"provider":"vi nex","isas":["x86"]}}""",
            """{"bridge":{"provider":"vinex","isas":["x86","x86"]}}""",
            """{"bridge":{"provider":"vinex","isas":["arm64-v8a"]}}""",
            """{"bridge":{"provider":"vinex","isas":["arm64","arm","x86_64","x86","arm"]}}""",
            """{"bridge":{"provider":7,"isas":["x86"]}}""",
        )
        for (abi in bad) {
            val m = manifest(abi)
            assertThat(m.abiNative).isEmpty()
            assertThat(m.bridgeIsas).isEmpty()
            assertThat(m.bridgeProvider).isNull()
        }
    }

    @Test
    fun `an abi value that is not an object is ignored`() {
        val m = manifest("\"vinex\"")
        assertThat(m.hasBridge).isFalse()
        assertThat(m.supportedAbis).hasSize(5)
    }

    @Test
    fun `native ABIs must be listed in supportedAbis`() {
        val m = manifest("""{"native":["arm64-v8a","x86"],"bridge":{"provider":"vinex","isas":["x86"]}}""", """["arm64-v8a"]""")
        assertThat(m.hasBridge).isFalse()
        assertThat(m.abiNative).isEmpty()
    }

    @Test
    fun `the limits are 8 ABIs and 4 ISAs`() {
        assertThat(AbiSpec.MAX_ABIS).isEqualTo(8)
        assertThat(AbiSpec.MAX_ISAS).isEqualTo(4)
        val all = manifest("""{"bridge":{"provider":"vinex","isas":["arm64","arm","x86_64","x86"]}}""")
        assertThat(all.bridgeIsas).hasSize(4)
    }
}
