package com.hexadecinull.vineos.ui.components

import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import com.hexadecinull.vineos.data.models.GpuBackend
import com.hexadecinull.vineos.util.GpuSupport

@Composable
fun gpuBackendLabel(backend: GpuBackend): String = stringResource(backend.labelRes)

/** What this device can do, probed once per process. */
@Composable
fun rememberGpuSupport(): GpuSupport.Info {
    val context = LocalContext.current
    return remember { GpuSupport.detect(context) }
}

/** The backends to offer in a picker. Vulkan is left out on devices where the probe found no usable Vulkan. */
fun GpuSupport.Info.offered(): List<GpuBackend> = GpuBackend.entries.filter { supports(it) }
