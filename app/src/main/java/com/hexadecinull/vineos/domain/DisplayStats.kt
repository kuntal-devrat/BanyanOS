package com.hexadecinull.vineos.domain

enum class Presenter(val code: Int, val label: String) {
    SOFTWARE(0, "Software"),
    GLES(1, "OpenGL ES"),
    VULKAN(2, "Vulkan"),
    ;

    companion object {
        fun fromCode(code: Int): Presenter? = entries.firstOrNull { it.code == code }
    }
}

data class DisplayStats(val drawnFps: Int, val guestFps: Int, val presenter: Presenter?, val width: Int, val height: Int)

class DisplayStatsMeter {
    private var lastAt = 0L
    private var lastDrawn = 0L
    private var lastGuest = 0L

    fun reset() {
        lastAt = 0L
        lastDrawn = 0L
        lastGuest = 0L
    }

    fun update(info: LongArray, nowMs: Long): DisplayStats? {
        if (info.size < INFO_PRESENTER + 1) return null
        val drawn = info[INFO_DRAWN]
        val guest = info[INFO_GUEST]
        val elapsed = nowMs - lastAt
        val first = lastAt == 0L || elapsed <= 0L
        val drawnFps = if (first) 0 else perSecond(drawn - lastDrawn, elapsed)
        val guestFps = if (first) 0 else perSecond(guest - lastGuest, elapsed)
        lastAt = nowMs
        lastDrawn = drawn
        lastGuest = guest
        return DisplayStats(
            drawnFps = drawnFps,
            guestFps = guestFps,
            presenter = Presenter.fromCode(info[INFO_PRESENTER].toInt()),
            width = info[INFO_WIDTH].toInt(),
            height = info[INFO_HEIGHT].toInt(),
        )
    }

    private fun perSecond(delta: Long, elapsedMs: Long): Int = (delta.coerceAtLeast(0L) * MS_PER_SECOND / elapsedMs).toInt()

    private companion object {
        const val INFO_WIDTH = 2
        const val INFO_HEIGHT = 3
        const val INFO_GUEST = 4
        const val INFO_DRAWN = 5
        const val INFO_PRESENTER = 6
        const val MS_PER_SECOND = 1000L
    }
}
