package com.hexadecinull.vineos.helper

import java.util.Locale

/** One finger. Coordinates are fractions of the screen, from 0 to 1. */
data class TouchPoint(val id: Int, val x: Float, val y: Float)

/** Lines for the small agent that runs inside the guest and injects input. They travel to it through the helper. */
object GuestProtocol {
    const val ACTION_DOWN = 0
    const val ACTION_UP = 1
    const val ACTION_MOVE = 2
    const val ACTION_CANCEL = 3
    const val ACTION_POINTER_DOWN = 5
    const val ACTION_POINTER_UP = 6

    /** "touch action index count" followed by "id x y" for each finger. Coordinates are clamped to the screen. */
    fun touchLine(action: Int, actionIndex: Int, points: List<TouchPoint>): String {
        val sb = StringBuilder("touch ").append(action).append(' ').append(actionIndex).append(' ').append(points.size)
        for (p in points) {
            sb.append(' ').append(p.id).append(' ')
            sb.append(String.format(Locale.ROOT, "%.4f %.4f", p.x.coerceIn(0f, 1f), p.y.coerceIn(0f, 1f)))
        }
        return sb.toString()
    }

    fun keyLine(keycode: Int, down: Boolean): String = "key $keycode ${if (down) 1 else 0}"

    fun textLine(text: String): String = "text " + HelperProtocol.escape(text)
}
