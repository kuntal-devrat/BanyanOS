package com.hexadecinull.vineos.ui.theme

import android.app.Activity
import android.os.Build
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.core.view.WindowCompat
import com.hexadecinull.vineos.data.models.AppSettings

/** Applies the colour scheme, typography and animation level from the settings. Dynamic colour is used only on Android 12 and newer. */
@Composable
fun VineOSTheme(settings: AppSettings, content: @Composable () -> Unit) {
    val dark = settings.themeMode.isDark(isSystemInDarkTheme())
    val context = LocalContext.current
    val useDynamic = settings.dynamicColor && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S
    val colorScheme = remember(settings.accent, useDynamic, dark, settings.amoled) {
        if (useDynamic) {
            val base = if (dark) dynamicDarkColorScheme(context) else dynamicLightColorScheme(context)
            if (dark && settings.amoled) base.toAmoled() else base
        } else {
            VineColors.scheme(settings.accent, dark, settings.amoled)
        }
    }

    val view = LocalView.current
    if (!view.isInEditMode) {
        SideEffect {
            val window = (view.context as Activity).window
            WindowCompat.getInsetsController(window, view).apply {
                isAppearanceLightStatusBars = !dark
                isAppearanceLightNavigationBars = !dark
            }
        }
    }

    ProvideAnimationLevel(settings.animations) {
        MaterialTheme(
            colorScheme = colorScheme,
            typography = VineTypography,
            content = content,
        )
    }
}
