package com.hexadecinull.vineos.data.repository

import com.hexadecinull.vineos.data.models.ROMImage
import kotlinx.serialization.Serializable

/** The catalogue file on the ROM server: a format version and the list of downloadable ROMs. */
@Serializable
data class ROMManifest(val version: Int = 1, val roms: List<ROMImage>)
