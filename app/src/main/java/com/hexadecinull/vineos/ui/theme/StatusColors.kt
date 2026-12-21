package com.hexadecinull.vineos.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.luminance
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.VMStatus

/** The colour of the status dot and chip. */
@Composable
fun VMStatus.color(): Color {
    val scheme = MaterialTheme.colorScheme
    val dark = scheme.background.luminance() < 0.5f
    val info = remember(dark) { Tonal.color(212f, 0.6f, if (dark) 76f else 40f) }
    return when (this) {
        VMStatus.RUNNING -> scheme.primary
        VMStatus.STOPPED -> scheme.outline
        VMStatus.BOOTING -> scheme.tertiary
        VMStatus.ERROR -> scheme.error
        VMStatus.PAUSED -> info
    }
}

/** The text for a status. */
fun VMStatus.labelRes(): Int = when (this) {
    VMStatus.RUNNING -> R.string.status_running
    VMStatus.STOPPED -> R.string.status_stopped
    VMStatus.BOOTING -> R.string.status_booting
    VMStatus.ERROR -> R.string.status_error
    VMStatus.PAUSED -> R.string.status_paused
}
