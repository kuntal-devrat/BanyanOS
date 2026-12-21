package com.hexadecinull.vineos.data.models

import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull

/** The optional "abi" section of a ROM's manifest.json, validated because the manifest is untrusted. An empty [native] means "every supported ABI". */
data class AbiSpec(val native: List<String>, val bridgeProvider: String?, val bridgeIsas: List<String>) {
    companion object {
        const val MAX_ABIS = 8
        const val MAX_ISAS = 4

        private val providerName = Regex("^[a-z0-9]{1,16}$")

        private fun text(element: JsonElement?): String? = (element as? JsonPrimitive)?.takeIf { it.isString }?.contentOrNull

        private fun names(element: JsonElement?, known: List<String>, max: Int): List<String>? {
            val array = element as? JsonArray ?: return null
            if (array.isEmpty() || array.size > max) return null
            val out = array.map { text(it) ?: return null }
            if (out.any { it !in known } || out.toSet().size != out.size) return null
            return out
        }

        /** Null when the section is missing or anything in it is not acceptable, so a bad manifest never turns the bridge on. */
        fun parse(obj: JsonObject?, supportedAbis: List<String>): AbiSpec? {
            if (obj == null) return null
            val native = if (obj.containsKey("native")) names(obj["native"], AbiCompat.ALL_ABIS, MAX_ABIS) ?: return null else emptyList()
            if (native.any { it !in supportedAbis }) return null
            var provider: String? = null
            var isas = emptyList<String>()
            if (obj.containsKey("bridge")) {
                val bridge = obj["bridge"] as? JsonObject ?: return null
                provider = text(bridge["provider"])?.takeIf { providerName.matches(it) } ?: return null
                isas = names(bridge["isas"], AbiCompat.ALL_ISAS, MAX_ISAS) ?: return null
            }
            return AbiSpec(native, provider, isas)
        }

        fun fromManifestRoot(root: JsonObject, supportedAbis: List<String>): AbiSpec? = parse(root["abi"] as? JsonObject, supportedAbis)
    }
}
