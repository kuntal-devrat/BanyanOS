package com.hexadecinull.vineos.ui.theme

import androidx.compose.ui.graphics.Color
import kotlin.math.pow

/** Colours picked by relative luminance, so tone 40 on tone 90 has the same contrast whatever the hue. */
object Tonal {
    private fun srgbToLinear(c: Double): Double = if (c <= 0.04045) c / 12.92 else ((c + 0.055) / 1.055).pow(2.4)

    private fun luminance(r: Double, g: Double, b: Double): Double =
        0.2126 * srgbToLinear(r) + 0.7152 * srgbToLinear(g) + 0.0722 * srgbToLinear(b)

    private fun toneToY(tone: Double): Double = when {
        tone <= 0.0 -> 0.0
        tone >= 100.0 -> 1.0
        tone > 8.0 -> ((tone + 16.0) / 116.0).pow(3)
        else -> tone / 903.2962963
    }

    private fun channel(p: Double, q: Double, t0: Double): Double {
        var t = t0
        if (t < 0.0) t += 1.0
        if (t > 1.0) t -= 1.0
        return when {
            t < 1.0 / 6.0 -> p + (q - p) * 6.0 * t
            t < 0.5 -> q
            t < 2.0 / 3.0 -> p + (q - p) * (2.0 / 3.0 - t) * 6.0
            else -> p
        }
    }

    private fun hslToRgb(hue: Double, sat: Double, light: Double): DoubleArray {
        if (sat == 0.0) return doubleArrayOf(light, light, light)
        val h = (((hue % 360.0) + 360.0) % 360.0) / 360.0
        val q = if (light < 0.5) light * (1.0 + sat) else light + sat - light * sat
        val p = 2.0 * light - q
        return doubleArrayOf(channel(p, q, h + 1.0 / 3.0), channel(p, q, h), channel(p, q, h - 1.0 / 3.0))
    }

    fun color(hue: Float, sat: Float, tone: Float): Color {
        val target = toneToY(tone.toDouble())
        var lo = 0.0
        var hi = 1.0
        repeat(24) {
            val mid = (lo + hi) / 2.0
            val rgb = hslToRgb(hue.toDouble(), sat.toDouble(), mid)
            if (luminance(rgb[0], rgb[1], rgb[2]) < target) lo = mid else hi = mid
        }
        val rgb = hslToRgb(hue.toDouble(), sat.toDouble(), (lo + hi) / 2.0)
        return Color(
            red = rgb[0].coerceIn(0.0, 1.0).toFloat(),
            green = rgb[1].coerceIn(0.0, 1.0).toFloat(),
            blue = rgb[2].coerceIn(0.0, 1.0).toFloat(),
        )
    }
}

/** Hue and saturation pairs for the colour roles of one accent. */
class PaletteSpec(
    val primary: Pair<Float, Float>,
    val secondary: Pair<Float, Float>,
    val tertiary: Pair<Float, Float>,
    val error: Pair<Float, Float>,
    val neutral: Pair<Float, Float>,
    val neutralVariant: Pair<Float, Float>,
) {
    fun tone(which: Pair<Float, Float>, tone: Int): Color = Tonal.color(which.first, which.second, tone.toFloat())
}
