package com.hexadecinull.vineos.ui.theme

import androidx.compose.material3.ColorScheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.ui.graphics.Color
import com.hexadecinull.vineos.data.models.AccentColor

/** Builds the Material colour scheme from an accent using tonal steps of one hue, so text and background pairs keep their contrast. */
object VineColors {
    val Brand = Color(0xFF0C1D15)
    val Leaf = Color(0xFF8FE536)

    private val vineSpec = PaletteSpec(
        primary = 92f to 0.62f,
        secondary = 100f to 0.16f,
        tertiary = 42f to 0.55f,
        error = 5f to 0.70f,
        neutral = 100f to 0.05f,
        neutralVariant = 100f to 0.09f,
    )

    /** The hue and saturation each colour role uses for this accent. */
    fun spec(accent: AccentColor): PaletteSpec {
        if (accent == AccentColor.VINE) return vineSpec
        val hue = accent.hue
        return PaletteSpec(
            primary = hue to 0.62f,
            secondary = hue to 0.16f,
            tertiary = ((hue + 60f) % 360f) to 0.50f,
            error = 5f to 0.70f,
            neutral = hue to 0.05f,
            neutralVariant = hue to 0.09f,
        )
    }

    /** The swatch shown in the accent picker. */
    fun preview(accent: AccentColor): Color = Tonal.color(accent.hue, 0.62f, 60f)

    /** Light, dark, or dark with true black surfaces for OLED screens. */
    fun scheme(accent: AccentColor, dark: Boolean, amoled: Boolean): ColorScheme {
        val s = spec(accent)
        return if (dark) darkScheme(s, amoled) else lightScheme(s)
    }

    private fun darkScheme(s: PaletteSpec, amoled: Boolean): ColorScheme {
        val base = darkColorScheme(
            primary = s.tone(s.primary, 80),
            onPrimary = s.tone(s.primary, 20),
            primaryContainer = s.tone(s.primary, 30),
            onPrimaryContainer = s.tone(s.primary, 90),
            inversePrimary = s.tone(s.primary, 40),
            secondary = s.tone(s.secondary, 80),
            onSecondary = s.tone(s.secondary, 20),
            secondaryContainer = s.tone(s.secondary, 30),
            onSecondaryContainer = s.tone(s.secondary, 90),
            tertiary = s.tone(s.tertiary, 80),
            onTertiary = s.tone(s.tertiary, 20),
            tertiaryContainer = s.tone(s.tertiary, 30),
            onTertiaryContainer = s.tone(s.tertiary, 90),
            error = s.tone(s.error, 80),
            onError = s.tone(s.error, 20),
            errorContainer = s.tone(s.error, 30),
            onErrorContainer = s.tone(s.error, 90),
            background = s.tone(s.neutral, 6),
            onBackground = s.tone(s.neutral, 90),
            surface = s.tone(s.neutral, 6),
            onSurface = s.tone(s.neutral, 90),
            surfaceVariant = s.tone(s.neutralVariant, 30),
            onSurfaceVariant = s.tone(s.neutralVariant, 80),
            surfaceTint = s.tone(s.primary, 80),
            inverseSurface = s.tone(s.neutral, 90),
            inverseOnSurface = s.tone(s.neutral, 20),
            outline = s.tone(s.neutralVariant, 60),
            outlineVariant = s.tone(s.neutralVariant, 30),
            scrim = Color.Black,
            surfaceBright = s.tone(s.neutral, 24),
            surfaceDim = s.tone(s.neutral, 6),
            surfaceContainerLowest = s.tone(s.neutral, 4),
            surfaceContainerLow = s.tone(s.neutral, 10),
            surfaceContainer = s.tone(s.neutral, 12),
            surfaceContainerHigh = s.tone(s.neutral, 17),
            surfaceContainerHighest = s.tone(s.neutral, 22),
        )
        return if (amoled) base.toAmoled(s) else base
    }

    private fun lightScheme(s: PaletteSpec): ColorScheme = lightColorScheme(
        primary = s.tone(s.primary, 40),
        onPrimary = s.tone(s.primary, 100),
        primaryContainer = s.tone(s.primary, 90),
        onPrimaryContainer = s.tone(s.primary, 10),
        inversePrimary = s.tone(s.primary, 80),
        secondary = s.tone(s.secondary, 40),
        onSecondary = s.tone(s.secondary, 100),
        secondaryContainer = s.tone(s.secondary, 90),
        onSecondaryContainer = s.tone(s.secondary, 10),
        tertiary = s.tone(s.tertiary, 40),
        onTertiary = s.tone(s.tertiary, 100),
        tertiaryContainer = s.tone(s.tertiary, 90),
        onTertiaryContainer = s.tone(s.tertiary, 10),
        error = s.tone(s.error, 40),
        onError = s.tone(s.error, 100),
        errorContainer = s.tone(s.error, 90),
        onErrorContainer = s.tone(s.error, 10),
        background = s.tone(s.neutral, 98),
        onBackground = s.tone(s.neutral, 10),
        surface = s.tone(s.neutral, 98),
        onSurface = s.tone(s.neutral, 10),
        surfaceVariant = s.tone(s.neutralVariant, 90),
        onSurfaceVariant = s.tone(s.neutralVariant, 30),
        surfaceTint = s.tone(s.primary, 40),
        inverseSurface = s.tone(s.neutral, 20),
        inverseOnSurface = s.tone(s.neutral, 95),
        outline = s.tone(s.neutralVariant, 50),
        outlineVariant = s.tone(s.neutralVariant, 80),
        scrim = Color.Black,
        surfaceBright = s.tone(s.neutral, 98),
        surfaceDim = s.tone(s.neutral, 87),
        surfaceContainerLowest = s.tone(s.neutral, 100),
        surfaceContainerLow = s.tone(s.neutral, 96),
        surfaceContainer = s.tone(s.neutral, 94),
        surfaceContainerHigh = s.tone(s.neutral, 92),
        surfaceContainerHighest = s.tone(s.neutral, 90),
    )
}

/** Pushes the surfaces to black but keeps the containers slightly lighter, so cards stay visible on a black background. */
fun ColorScheme.toAmoled(spec: PaletteSpec? = null): ColorScheme = copy(
    background = Color.Black,
    surface = Color.Black,
    surfaceDim = Color.Black,
    surfaceContainerLowest = Color.Black,
    surfaceContainerLow = spec?.tone(spec.neutral, 5) ?: surfaceContainerLow,
    surfaceContainer = spec?.tone(spec.neutral, 8) ?: surfaceContainer,
    surfaceContainerHigh = spec?.tone(spec.neutral, 12) ?: surfaceContainerHigh,
    surfaceContainerHighest = spec?.tone(spec.neutral, 16) ?: surfaceContainerHighest,
)
