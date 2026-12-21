package com.hexadecinull.vineos.engine.banyan

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.ImageFormat
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.media.Image
import android.media.ImageReader
import android.net.LocalServerSocket
import android.net.LocalSocket
import android.os.Handler
import android.os.HandlerThread
import androidx.core.content.ContextCompat
import com.hexadecinull.vineos.util.VineLog
import java.io.DataInputStream
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Rootless host Camera2 bridge for BanyanOS guest camera.default.so.
 * Listens on abstract Unix socket @banyan_cam_<sid> and streams real back-camera
 * NV21 preview frames + JPEG still captures when CAMERA permission is granted.
 */
class BanyanCameraBridge(private val context: Context) {
    private val running = AtomicBoolean(false)
    private var serverSocket: LocalServerSocket? = null
    private var acceptThread: Thread? = null

    fun start(sessionId: String) {
        stop()
        if (sessionId.isBlank()) return
        val sockName = "banyan_cam_$sessionId"
        val srv = runCatching { LocalServerSocket(sockName) }.getOrElse {
            VineLog.w(VineLog.TAG_ENGINE, "Camera bridge bind @$sockName failed: ${it.message}")
            return
        }
        serverSocket = srv
        running.set(true)
        acceptThread = Thread({
            VineLog.i(VineLog.TAG_ENGINE, "Camera bridge listening on @$sockName")
            while (running.get()) {
                val client = runCatching { srv.accept() }.getOrNull() ?: break
                Thread({ handleClient(client) }, "banyan-cam-client").apply {
                    isDaemon = true
                    start()
                }
            }
        }, "banyan-cam-accept").apply {
            isDaemon = true
            start()
        }
    }

    fun stop() {
        running.set(false)
        runCatching { serverSocket?.close() }
        serverSocket = null
        acceptThread = null
    }

    private fun handleClient(client: LocalSocket) {
        val granted = ContextCompat.checkSelfPermission(context, Manifest.permission.CAMERA) ==
            PackageManager.PERMISSION_GRANTED
        if (!granted) {
            VineLog.w(VineLog.TAG_ENGINE, "Camera bridge: CAMERA permission not granted; guest falls back to test pattern")
            runCatching { client.close() }
            return
        }
        val inp = runCatching { DataInputStream(client.inputStream) }.getOrNull() ?: return
        val out = runCatching { client.outputStream }.getOrNull() ?: return
        val outLock = Any()
        val cmdBuf = ByteArray(16)
        var camThread: HandlerThread? = null
        var cameraDevice: CameraDevice? = null
        var captureSession: CameraCaptureSession? = null
        var yuvReader: ImageReader? = null
        var jpegReader: ImageReader? = null

        fun closeCamera() {
            runCatching { captureSession?.close() }
            captureSession = null
            runCatching { cameraDevice?.close() }
            cameraDevice = null
            runCatching { yuvReader?.close() }
            yuvReader = null
            runCatching { jpegReader?.close() }
            jpegReader = null
            runCatching { camThread?.quitSafely() }
            camThread = null
        }

        fun sendFrame(kind: Int, width: Int, height: Int, data: ByteArray): Boolean {
            val hdr = ByteBuffer.allocate(20).order(ByteOrder.LITTLE_ENDIAN).apply {
                put("BFRM".toByteArray(Charsets.US_ASCII))
                putInt(kind)
                putInt(width)
                putInt(height)
                putInt(data.size)
            }.array()
            return synchronized(outLock) {
                runCatching {
                    out.write(hdr)
                    out.write(data)
                    out.flush()
                    true
                }.getOrDefault(false)
            }
        }

        @SuppressLint("MissingPermission")
        fun openBackCamera(reqW: Int, reqH: Int) {
            closeCamera()
            val w = reqW.coerceIn(160, 1280)
            val h = reqH.coerceIn(120, 960)
            val cm = context.getSystemService(Context.CAMERA_SERVICE) as? CameraManager ?: return
            val backId = cm.cameraIdList.firstOrNull { id ->
                cm.getCameraCharacteristics(id).get(CameraCharacteristics.LENS_FACING) ==
                    CameraCharacteristics.LENS_FACING_BACK
            } ?: cm.cameraIdList.firstOrNull() ?: return

            val ht = HandlerThread("banyan-cam2").also { it.start() }
            camThread = ht
            val handler = Handler(ht.looper)
            val yr = ImageReader.newInstance(w, h, ImageFormat.YUV_420_888, 2)
            val jr = ImageReader.newInstance(w, h, ImageFormat.JPEG, 2)
            yuvReader = yr
            jpegReader = jr
            var lastSentNs = 0L

            yr.setOnImageAvailableListener({ reader ->
                val img = reader.acquireLatestImage() ?: return@setOnImageAvailableListener
                try {
                    val now = System.nanoTime()
                    if (now - lastSentNs < 60_000_000L) return@setOnImageAvailableListener // ~15 fps cap
                    lastSentNs = now
                    val nv21 = yuv420888ToNv21(img)
                    sendFrame(KIND_NV21, img.width, img.height, nv21)
                } finally {
                    img.close()
                }
            }, handler)

            jr.setOnImageAvailableListener({ reader ->
                val img = reader.acquireLatestImage() ?: return@setOnImageAvailableListener
                try {
                    val buf = img.planes[0].buffer
                    val bytes = ByteArray(buf.remaining())
                    buf.get(bytes)
                    sendFrame(KIND_JPEG, img.width, img.height, bytes)
                } finally {
                    img.close()
                }
            }, handler)

            runCatching {
                cm.openCamera(backId, object : CameraDevice.StateCallback() {
                    override fun onOpened(device: CameraDevice) {
                        cameraDevice = device
                        val targets = listOf(yr.surface, jr.surface)
                        @Suppress("DEPRECATION")
                        device.createCaptureSession(targets, object : CameraCaptureSession.StateCallback() {
                            override fun onConfigured(session: CameraCaptureSession) {
                                captureSession = session
                                runCatching {
                                    val req = device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW).apply {
                                        addTarget(yr.surface)
                                    }.build()
                                    session.setRepeatingRequest(req, null, handler)
                                    VineLog.i(VineLog.TAG_ENGINE, "Camera2 bridge streaming back camera ($backId) ${w}x${h}")
                                }
                            }
                            override fun onConfigureFailed(session: CameraCaptureSession) {
                                VineLog.w(VineLog.TAG_ENGINE, "Camera2 capture session configure failed")
                            }
                        }, handler)
                    }
                    override fun onDisconnected(device: CameraDevice) = closeCamera()
                    override fun onError(device: CameraDevice, error: Int) {
                        VineLog.w(VineLog.TAG_ENGINE, "Camera2 error=$error")
                        closeCamera()
                    }
                }, handler)
            }.onFailure {
                VineLog.w(VineLog.TAG_ENGINE, "Camera2 openCamera failed: ${it.message}")
            }
        }

        fun triggerCapture() {
            val dev = cameraDevice ?: return
            val sess = captureSession ?: return
            val jr = jpegReader ?: return
            val h = camThread?.let { Handler(it.looper) }
            runCatching {
                val req = dev.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE).apply {
                    addTarget(jr.surface)
                }.build()
                sess.capture(req, null, h)
            }
        }

        try {
            while (running.get()) {
                inp.readFully(cmdBuf)
                val bb = ByteBuffer.wrap(cmdBuf).order(ByteOrder.LITTLE_ENDIAN)
                val m = ByteArray(4)
                bb.get(m)
                if (!m.contentEquals("BCAM".toByteArray(Charsets.US_ASCII))) break
                val op = bb.int
                val w = bb.int
                val h = bb.int
                when (op) {
                    OP_START -> openBackCamera(if (w > 0) w else 640, if (h > 0) h else 480)
                    OP_CAPTURE -> triggerCapture()
                    OP_STOP -> {
                        closeCamera()
                        break
                    }
                }
            }
        } catch (_: Throwable) {
        } finally {
            closeCamera()
            runCatching { client.close() }
        }
    }

    private fun yuv420888ToNv21(img: Image): ByteArray {
        val w = img.width
        val h = img.height
        val ySize = w * h
        val out = ByteArray(ySize + ySize / 2)
        val yPlane = img.planes[0]
        val uPlane = img.planes[1]
        val vPlane = img.planes[2]
        val yBuf = yPlane.buffer
        val yRowStride = yPlane.rowStride
        val yPixStride = yPlane.pixelStride
        var dst = 0
        for (row in 0 until h) {
            val rowOff = row * yRowStride
            if (yPixStride == 1) {
                yBuf.position(rowOff)
                yBuf.get(out, dst, w)
                dst += w
            } else {
                for (col in 0 until w) {
                    out[dst++] = yBuf.get(rowOff + col * yPixStride)
                }
            }
        }
        val uBuf = uPlane.buffer
        val vBuf = vPlane.buffer
        val uvRowStride = vPlane.rowStride
        val uvPixStride = vPlane.pixelStride
        val cw = w / 2
        val ch = h / 2
        for (row in 0 until ch) {
            val rOffV = row * uvRowStride
            val rOffU = row * uPlane.rowStride
            for (col in 0 until cw) {
                out[dst++] = vBuf.get(rOffV + col * uvPixStride)
                out[dst++] = uBuf.get(rOffU + col * uPlane.pixelStride)
            }
        }
        return out
    }

    companion object {
        private const val OP_START = 1
        private const val OP_STOP = 2
        private const val OP_CAPTURE = 3
        private const val KIND_NV21 = 1
        private const val KIND_JPEG = 2
    }
}
