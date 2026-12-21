package com.hexadecinull.vineos.domain

import com.hexadecinull.vineos.data.models.AbiSpec
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive

/** The part of a ROM's manifest.json Banyan Engine reads: ABIs, image checksums, and optional ABI bridge metadata. */
data class VromManifest(
    val supportedAbis: List<String>,
    val sha256: Map<String, String>,
    val engines: Set<String> = setOf(ENGINE_BANYAN),
    val abiNative: List<String> = emptyList(),
    val bridgeProvider: String? = null,
    val bridgeIsas: List<String> = emptyList(),
) {
    val supportsBanyan: Boolean get() = true

    val hasBridge: Boolean get() = bridgeProvider != null && bridgeIsas.isNotEmpty()

    /** True for ROMs with no 64 bit ARM build, such as Android 7. */
    val isArm32Only: Boolean get() = supportedAbis.isNotEmpty() &&
        supportedAbis.none { it == "arm64-v8a" } &&
        supportedAbis.any { it.startsWith("armeabi") }

    companion object {
        const val ENGINE_BANYAN = "banyan"

        /** A broken manifest gives an empty one instead of an error. */
        fun parse(text: String): VromManifest = runCatching {
            val root = Json.parseToJsonElement(text).jsonObject
            val sums = root["sha256"]?.jsonObject?.mapValues { it.value.jsonPrimitive.content }.orEmpty()
            val listed = root["engines"]?.jsonArray?.map { it.jsonPrimitive.content }?.toSet().orEmpty()
            val abis = root["supportedAbis"]?.jsonArray?.map { it.jsonPrimitive.content }.orEmpty()
            val abi = AbiSpec.fromManifestRoot(root, abis)
            VromManifest(
                supportedAbis = abis,
                sha256 = sums,
                engines = listed.ifEmpty { setOf(ENGINE_BANYAN) },
                abiNative = abi?.native.orEmpty(),
                bridgeProvider = abi?.bridgeProvider,
                bridgeIsas = abi?.bridgeIsas.orEmpty(),
            )
        }.getOrDefault(VromManifest(emptyList(), emptyMap()))
    }
}
