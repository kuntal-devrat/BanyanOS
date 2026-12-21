package com.hexadecinull.vineos.data.models

import android.os.Build
import com.hexadecinull.vineos.native.VineRuntime

/** How one ABI runs on a phone: its own code, the 32 bit mode of the CPU, the ROM's bridge, or not at all. */
enum class AbiRoute { NATIVE, COMPAT32, BRIDGE, UNAVAILABLE }

/** [own] is true when the ROM's own system ships libraries for the ABI, so a native route says the ROM itself can start. */
data class AbiVerdict(val abi: String, val route: AbiRoute, val reason: String, val own: Boolean = false)

data class AbiPlan(val verdicts: List<AbiVerdict>) {
    fun routeOf(abi: String): AbiRoute = verdicts.firstOrNull { it.abi == abi }?.route ?: AbiRoute.UNAVAILABLE

    val best: AbiRoute get() = verdicts.minOfOrNull { it.route } ?: AbiRoute.UNAVAILABLE
    val usesBridge: Boolean get() = verdicts.any { it.route == AbiRoute.BRIDGE }
    val usable: List<String> get() = verdicts.filter { it.route != AbiRoute.UNAVAILABLE }.map { it.abi }
    val blocked: List<AbiVerdict> get() = verdicts.filter { it.route == AbiRoute.UNAVAILABLE }

    /** True when one of the ROM's own ABIs runs without translation, which a ROM needs to start at all. */
    val systemRuns: Boolean get() = verdicts.any { it.own && (it.route == AbiRoute.NATIVE || it.route == AbiRoute.COMPAT32) }
}

/** Decides how each guest ABI runs on this phone: natively, in 32 bit mode, through the ROM's bridge, or not at all. */
object AbiCompat {
    const val ARM64_V8A   = "arm64-v8a"
    const val ARMEABI_V7A = "armeabi-v7a"
    const val ARMEABI     = "armeabi"
    const val X86_64      = "x86_64"
    const val X86         = "x86"

    const val ISA_ARM64  = "arm64"
    const val ISA_ARM    = "arm"
    const val ISA_X86_64 = "x86_64"
    const val ISA_X86    = "x86"

    val ALL_ABIS = listOf(ARM64_V8A, ARMEABI_V7A, ARMEABI, X86_64, X86)
    val ALL_ISAS = listOf(ISA_ARM64, ISA_ARM, ISA_X86_64, ISA_X86)

    enum class RunMode { NATIVE, COMPAT32, BRIDGE, UNAVAILABLE }

    /** False on chips that dropped 32 bit ARM, even though they still list armeabi-v7a as an ABI. */
    fun host32bitNative(): Boolean = !VineRuntime.isLoaded || runCatching { VineRuntime.hostSupportsAArch32() }.getOrDefault(true)

    private fun currentHostAbis(): List<String> = try {
        Build.SUPPORTED_ABIS?.toList().orEmpty()
    } catch (_: Throwable) {
        emptyList()
    }

    /** The Android native bridge name of the instruction set an ABI uses, or null for an unknown ABI. */
    fun isaOf(abi: String): String? = when (abi) {
        ARM64_V8A -> ISA_ARM64
        ARMEABI_V7A, ARMEABI -> ISA_ARM
        X86_64 -> ISA_X86_64
        X86 -> ISA_X86
        else -> null
    }

    /** "arm" or "x86", the family of CPU an ABI belongs to. */
    fun familyOf(abi: String): String? = when (abi) {
        ARM64_V8A, ARMEABI_V7A, ARMEABI -> "arm"
        X86_64, X86 -> "x86"
        else -> null
    }

    private fun is64Bit(abi: String) = abi == ARM64_V8A || abi == X86_64

    private fun label(abi: String): String = when (abi) {
        ARM64_V8A -> "64 bit ARM"
        ARMEABI_V7A, ARMEABI -> "32 bit ARM"
        X86_64 -> "64 bit x86"
        X86 -> "32 bit x86"
        else -> abi
    }

    /** Only the phone's primary ABI counts, because a 64 bit only app process cannot load 32 bit libraries. */
    private fun directRoute(abi: String, primary: String?, native32: Boolean): AbiRoute? = when (primary) {
        ARM64_V8A -> when (abi) {
            ARM64_V8A -> AbiRoute.NATIVE
            ARMEABI_V7A, ARMEABI -> if (native32) AbiRoute.COMPAT32 else null
            else -> null
        }
        ARMEABI_V7A -> if (abi == ARMEABI_V7A || abi == ARMEABI) AbiRoute.NATIVE else null
        ARMEABI -> if (abi == ARMEABI) AbiRoute.NATIVE else null
        X86_64 -> when (abi) {
            X86_64 -> AbiRoute.NATIVE
            X86 -> AbiRoute.COMPAT32
            else -> null
        }
        X86 -> if (abi == X86) AbiRoute.NATIVE else null
        else -> null
    }

    private fun verdict(abi: String, owns: Boolean, bridgeIsas: Set<String>, primary: String?, native32: Boolean): AbiVerdict {
        val isa = isaOf(abi) ?: return AbiVerdict(abi, AbiRoute.UNAVAILABLE, "BanyanOS does not know the ABI $abi.")
        val name = label(abi)
        val direct = directRoute(abi, primary, native32)
        if (direct != null && owns) {
            val why = if (direct == AbiRoute.NATIVE) "Runs natively on this phone." else "This phone runs $name code in its 32 bit mode."
            return AbiVerdict(abi, direct, why, true)
        }
        val hostKnown = primary != null && primary in ALL_ABIS
        val host64 = primary == ARM64_V8A || primary == X86_64
        if (hostKnown && isa in bridgeIsas) {
            val why = when {
                direct != null -> "This ROM has no $name libraries. Its bridge translates $name code, which is slower."
                is64Bit(abi) && !host64 ->
                    "This phone has a 32 bit processor. The ROM's bridge translates $name code, slower and limited to 4 GiB of memory."
                else -> "This phone cannot run $name code. The ROM's bridge translates it, which is slower."
            }
            return AbiVerdict(abi, AbiRoute.BRIDGE, why, owns)
        }
        val why = when {
            !hostKnown -> "This phone's processor is not known."
            direct != null -> "This ROM has no $name libraries and no bridge for them."
            bridgeIsas.isEmpty() -> "This phone cannot run $name code and this ROM has no bridge to translate it."
            else -> "This phone cannot run $name code and the ROM's bridge does not translate it."
        }
        return AbiVerdict(abi, AbiRoute.UNAVAILABLE, why, owns)
    }

    /** An empty [native] list means the ROM names none, so every ABI in [abis] counts as the ROM's own. */
    fun plan(abis: List<String>, native: List<String>, bridgeIsas: List<String>, hostAbis: List<String>, native32: Boolean): AbiPlan {
        val own = native.ifEmpty { abis }.toSet()
        val isas = bridgeIsas.toSet()
        val primary = hostAbis.firstOrNull()
        return AbiPlan(
            abis.distinct().map { abi ->
                verdict(abi, abi in own || (abi == ARMEABI && ARMEABI_V7A in own), isas, primary, native32)
            },
        )
    }

    fun planFor(rom: ROMImage, hostAbis: List<String> = currentHostAbis(), native32: Boolean = true): AbiPlan =
        plan(rom.supportedAbis, rom.abiNative, rom.bridgeIsas, hostAbis, native32)

    private fun AbiRoute.toRunMode(): RunMode = when (this) {
        AbiRoute.NATIVE -> RunMode.NATIVE
        AbiRoute.COMPAT32 -> RunMode.COMPAT32
        AbiRoute.BRIDGE -> RunMode.BRIDGE
        AbiRoute.UNAVAILABLE -> RunMode.UNAVAILABLE
    }

    fun hostCanRun(
        guestAbi: String,
        hostAbis: List<String> = currentHostAbis(),
        native32: Boolean = true,
        native: List<String> = listOf(guestAbi),
        bridgeIsas: List<String> = emptyList(),
    ): RunMode = plan(listOf(guestAbi), native, bridgeIsas, hostAbis, native32).routeOf(guestAbi).toRunMode()

    /** The best mode over the ROM's ABIs, unavailable when the ROM's own system cannot start on this phone. */
    fun romRunMode(
        rom: ROMImage,
        hostAbis: List<String> = currentHostAbis(),
        native32: Boolean = true,
        native: List<String> = rom.abiNative,
        bridgeIsas: List<String> = rom.bridgeIsas,
    ): RunMode {
        val plan = plan(rom.supportedAbis, native, bridgeIsas, hostAbis, native32)
        return if (plan.systemRuns) plan.best.toRunMode() else RunMode.UNAVAILABLE
    }
}
