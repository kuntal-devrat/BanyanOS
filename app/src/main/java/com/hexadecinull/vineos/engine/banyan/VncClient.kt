package com.hexadecinull.vineos.engine.banyan

import android.graphics.Bitmap
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.Closeable
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicBoolean

/** Minimal RFB 3.3 / 3.8 client (Raw 32bpp RGBX + DesktopSize + QEMU Extended Key Event) for Banyan legacy-ISO guests on 127.0.0.1. */
class VncClient(private val host: String = "127.0.0.1", private val port: Int = 5900) : Closeable {
    private var socket: Socket? = null
    private var input: DataInputStream? = null
    private var output: DataOutputStream? = null
    private val running = AtomicBoolean(false)

    var width: Int = 0
        private set
    var height: Int = 0
        private set
    var desktopName: String = ""
        private set

    fun connect(timeoutMs: Int = 10_000) {
        val sock = Socket()
        sock.tcpNoDelay = true
        sock.connect(InetSocketAddress(host, port), timeoutMs)
        val dis = DataInputStream(BufferedInputStream(sock.getInputStream()))
        val dos = DataOutputStream(BufferedOutputStream(sock.getOutputStream()))

        val serverVerBytes = ByteArray(12)
        dis.readFully(serverVerBytes)
        val serverVer = String(serverVerBytes, Charsets.US_ASCII)
        if (!serverVer.startsWith("RFB ")) throw IOException("Not a VNC/RFB server: $serverVer")
        val minor = serverVer.substring(8, 11).toIntOrNull() ?: 3
        val replyVer = if (minor >= 8) "RFB 003.008\n" else "RFB 003.003\n"
        dos.write(replyVer.toByteArray(Charsets.US_ASCII))
        dos.flush()

        if (minor >= 8) {
            val count = dis.readUnsignedByte()
            if (count == 0) {
                val len = dis.readInt()
                val msg = ByteArray(len)
                dis.readFully(msg)
                throw IOException("VNC rejected connection: ${String(msg, Charsets.UTF_8)}")
            }
            val types = ByteArray(count)
            dis.readFully(types)
            if (1.toByte() !in types) throw IOException("VNC server requires unsupported auth")
            dos.writeByte(1)
            dos.flush()
            val secResult = dis.readInt()
            if (secResult != 0) throw IOException("VNC security handshake failed ($secResult)")
        } else {
            val secType = dis.readInt()
            if (secType != 1) throw IOException("VNC 3.3 requires unsupported auth ($secType)")
        }

        dos.writeByte(1)
        dos.flush()

        width = dis.readUnsignedShort()
        height = dis.readUnsignedShort()
        val pixelFormat = ByteArray(16)
        dis.readFully(pixelFormat)
        val nameLen = dis.readInt().coerceIn(0, 4096)
        val nameBytes = ByteArray(nameLen)
        dis.readFully(nameBytes)
        desktopName = String(nameBytes, Charsets.UTF_8)

        dos.writeByte(0)
        dos.writeByte(0)
        dos.writeByte(0)
        dos.writeByte(0)
        dos.writeByte(32)
        dos.writeByte(24)
        dos.writeByte(0)
        dos.writeByte(1)
        dos.writeShort(255)
        dos.writeShort(255)
        dos.writeShort(255)
        dos.writeByte(16)
        dos.writeByte(8)
        dos.writeByte(0)
        dos.writeByte(0)
        dos.writeByte(0)
        dos.writeByte(0)

        dos.writeByte(2)
        dos.writeByte(0)
        dos.writeShort(3)
        dos.writeInt(0)
        dos.writeInt(-223)
        dos.writeInt(-258)
        dos.flush()

        socket = sock
        input = dis
        output = dos
        running.set(true)
    }

    fun requestUpdate(incremental: Boolean) {
        val dos = output ?: return
        synchronized(dos) {
            dos.writeByte(3)
            dos.writeByte(if (incremental) 1 else 0)
            dos.writeShort(0)
            dos.writeShort(0)
            dos.writeShort(width)
            dos.writeShort(height)
            dos.flush()
        }
    }

    fun readMessage(bitmap: Bitmap): Pair<Boolean, Bitmap> {
        val dis = input ?: return false to bitmap
        var current = bitmap
        var updated = false
        when (val msgType = dis.readUnsignedByte()) {
            0 -> {
                dis.readUnsignedByte()
                val rects = dis.readUnsignedShort()
                for (i in 0 until rects) {
                    val x = dis.readUnsignedShort()
                    val y = dis.readUnsignedShort()
                    val w = dis.readUnsignedShort()
                    val h = dis.readUnsignedShort()
                    val encoding = dis.readInt()
                    when (encoding) {
                        0 -> {
                            val raw = ByteArray(w * h * 4)
                            dis.readFully(raw)
                            val pixels = IntArray(w * h)
                            val buf = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN)
                            for (p in pixels.indices) {
                                pixels[p] = (0xFF shl 24) or (buf.int and 0x00FFFFFF)
                            }
                            if (x + w <= current.width && y + h <= current.height) {
                                current.setPixels(pixels, 0, w, x, y, w, h)
                            }
                            updated = true
                        }
                        -258 -> Unit
                        -223 -> {
                            if (w > 0 && h > 0 && (w != current.width || h != current.height)) {
                                width = w
                                height = h
                                current = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
                                updated = true
                            }
                        }
                        else -> throw IOException("Unsupported VNC encoding: $encoding")
                    }
                }
            }
            1 -> {
                dis.readUnsignedByte()
                dis.readUnsignedShort()
                val n = dis.readUnsignedShort()
                dis.skipBytes(n * 6)
            }
            2 -> Unit
            3 -> {
                dis.readByte()
                dis.readByte()
                dis.readByte()
                val len = dis.readInt().coerceAtLeast(0)
                dis.skipBytes(len)
            }
            else -> throw IOException("Unknown VNC server message: $msgType")
        }
        return updated to current
    }

    fun sendPointer(x: Int, y: Int, buttonMask: Int) {
        val dos = output ?: return
        synchronized(dos) {
            dos.writeByte(5)
            dos.writeByte(buttonMask and 0xFF)
            dos.writeShort(x.coerceIn(0, width.coerceAtLeast(1) - 1))
            dos.writeShort(y.coerceIn(0, height.coerceAtLeast(1) - 1))
            dos.flush()
        }
    }

    fun sendKey(keysym: Int, down: Boolean) {
        val dos = output ?: return
        synchronized(dos) {
            dos.writeByte(4)
            dos.writeByte(if (down) 1 else 0)
            dos.writeShort(0)
            dos.writeInt(keysym)
            dos.flush()
        }
    }

    fun sendXtKey(keysym: Int, xtCode: Int, down: Boolean) {
        val dos = output ?: return
        val normalized = if (xtCode >= 0xE000) 0x80 or (xtCode and 0x7F) else xtCode
        synchronized(dos) {
            dos.writeByte(255)
            dos.writeByte(0)
            dos.writeShort(if (down) 1 else 0)
            dos.writeInt(keysym)
            dos.writeInt(normalized)
            dos.flush()
        }
    }

    override fun close() {
        running.set(false)
        runCatching { socket?.close() }
        socket = null
        input = null
        output = null
    }
}
