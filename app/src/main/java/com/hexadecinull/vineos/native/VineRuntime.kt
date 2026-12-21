package com.hexadecinull.vineos.native

import android.view.Surface

/** JNI bridge to libvine_runtime.so. If the library cannot load, [isLoaded] stays false and the app runs without native features. */
object VineRuntime {
    val isLoaded: Boolean = try {
        System.loadLibrary("vine_runtime")
        true
    } catch (_: UnsatisfiedLinkError) {
        false
    }

    external fun getRuntimeVersion(): String

    external fun hostSupportsAArch32(): Boolean

    external fun probeHost(): String

    external fun verifyTranslator(path: String): Boolean

    external fun openDisplay(vinefbPath: String): Long

    external fun closeDisplay(handle: Long)

    external fun attachSurface(handle: Long, surface: Surface?)

    external fun detachSurface(handle: Long)

    external fun setFrameRateLimit(handle: Long, fps: Int)

    external fun startRendering(handle: Long): Boolean

    external fun stopRendering(handle: Long)

    external fun displayInfo(handle: Long): LongArray

    /** Chooses how frames reach the screen: 0 software, 1 OpenGL ES, 2 Vulkan. The native side falls back by itself. */
    external fun setDisplayBackend(handle: Long, kind: Int)

    external fun displayNote(handle: Long): String

    /** "usable|apiVersion|gpuName|note", see GpuSupport.parseVulkanProbe. */
    external fun probeVulkan(): String

    /** Takes over [fd], a connected stream to the guest's VineLink port, and mirrors its frames into the vinefb file. Returns 0 on failure. */
    external fun openLink(fd: Int, vinefbPath: String, maxWidth: Int, maxHeight: Int): Long

    external fun closeLink(handle: Long)

    /** "connected|width|height|frames|bytesIn|fpsTimes10|error". */
    external fun linkInfo(handle: Long): String

    external fun linkSetFps(handle: Long, fps: Int)

    external fun linkRequestKeyframe(handle: Long)

    external fun linkLastError(): String

    external fun startBanyanAudio(sessionId: String): Boolean

    external fun stopBanyanAudio()

    external fun startBanyanGpu(sessionId: String): Boolean

    external fun stopBanyanGpu()

    external fun attachBanyanGpuSurface(surface: Surface?)

    external fun presentBanyanRgbaGpu(fbPath: String, width: Int, height: Int): Boolean

    external fun isBanyanGpuActive(): Boolean

    external fun probeBanyanGpu(): String

    external fun sendBanyanTouch(sessionId: String, slot: Int, x: Int, y: Int): Boolean

    external fun sendBanyanKey(sessionId: String, keycode: Int, pressed: Boolean): Boolean
}
