package com.hexadecinull.vineos.ui.theme

import androidx.compose.ui.graphics.Color
import com.google.common.truth.Truth.assertThat
import com.hexadecinull.vineos.data.models.AccentColor
import kotlin.math.pow
import org.junit.Test

class TonalContrastTest {
    private fun channel(c: Float): Double = c.toDouble().let { if (it <= 0.04045) it / 12.92 else ((it + 0.055) / 1.055).pow(2.4) }

    private fun luminance(c: Color): Double = 0.2126 * channel(c.red) + 0.7152 * channel(c.green) + 0.0722 * channel(c.blue)

    private fun contrast(a: Color, b: Color): Double {
        val la = luminance(a)
        val lb = luminance(b)
        return (maxOf(la, lb) + 0.05) / (minOf(la, lb) + 0.05)
    }

    @Test
    fun `tone zero is black and tone one hundred is white`() {
        val black = Tonal.color(100f, 0.5f, 0f)
        val white = Tonal.color(100f, 0.5f, 100f)
        assertThat(luminance(black)).isLessThan(0.001)
        assertThat(luminance(white)).isGreaterThan(0.99)
    }

    @Test
    fun `lightness rises monotonically with tone`() {
        var previous = -1.0
        for (tone in 0..100 step 10) {
            val y = luminance(Tonal.color(92f, 0.62f, tone.toFloat()))
            assertThat(y).isAtLeast(previous)
            previous = y
        }
    }

    @Test
    fun `text on every role stays readable in every accent and mode`() {
        for (accent in AccentColor.entries) {
            for ((dark, amoled) in listOf(true to false, true to true, false to false)) {
                val s = VineColors.scheme(accent, dark, amoled)
                val pairs = listOf(
                    s.primary to s.onPrimary,
                    s.primaryContainer to s.onPrimaryContainer,
                    s.secondaryContainer to s.onSecondaryContainer,
                    s.tertiaryContainer to s.onTertiaryContainer,
                    s.errorContainer to s.onErrorContainer,
                    s.surface to s.onSurface,
                    s.surfaceContainer to s.onSurface,
                    s.surfaceContainerHighest to s.onSurface,
                    s.surfaceVariant to s.onSurfaceVariant,
                    s.surface to s.onSurfaceVariant,
                    s.inverseSurface to s.inverseOnSurface,
                )
                for ((background, foreground) in pairs) {
                    assertThat(contrast(background, foreground)).isAtLeast(4.5)
                }
            }
        }
    }

    @Test
    fun `amoled keeps the main backgrounds pure black`() {
        val s = VineColors.scheme(AccentColor.VINE, dark = true, amoled = true)
        assertThat(s.background).isEqualTo(Color.Black)
        assertThat(s.surface).isEqualTo(Color.Black)
        assertThat(s.surfaceContainer).isNotEqualTo(Color.Black)
    }

    @Test
    fun `containers are never the purple tinted material defaults`() {
        val s = VineColors.scheme(AccentColor.VINE, dark = true, amoled = false)
        assertThat(s.surfaceContainer.green).isAtLeast(s.surfaceContainer.red)
        assertThat(s.surfaceContainer.green).isAtLeast(s.surfaceContainer.blue)
    }
}
