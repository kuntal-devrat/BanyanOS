package com.hexadecinull.vineos.data.models

import androidx.annotation.StringRes
import com.hexadecinull.vineos.R

/** When the on screen back, home and recents buttons are shown: hidden (3-finger gesture), auto-hide, always floating, or fixed 3-button bottom bar. */
enum class NavButtonsMode(@StringRes val labelRes: Int, @StringRes val descRes: Int) {
    HIDDEN(R.string.nav_hidden, R.string.nav_hidden_desc),
    AUTO_HIDE(R.string.nav_auto_hide, R.string.nav_auto_hide_desc),
    ALWAYS(R.string.nav_always, R.string.nav_always_desc),
    BOTTOM_BAR(R.string.nav_bottom_bar, R.string.nav_bottom_bar_desc),
    ;

    companion object {
        fun fromName(name: String?): NavButtonsMode = entries.firstOrNull { it.name == name } ?: BOTTOM_BAR
    }
}

/** FILL gives the guest the phone's own shape, KEEP_ASPECT a standard 9 by 16 picture. */
enum class ScreenFit(@StringRes val labelRes: Int, @StringRes val descRes: Int) {
    FILL(R.string.fit_fill, R.string.fit_fill_desc),
    KEEP_ASPECT(R.string.fit_aspect, R.string.fit_aspect_desc),
    ;

    companion object {
        fun fromName(name: String?): ScreenFit = entries.firstOrNull { it.name == name } ?: FILL
    }
}

/** The longest side the guest may use. Lower values render and convert faster. */
enum class GuestResolution(@StringRes val labelRes: Int, val longSide: Int, @StringRes val descRes: Int) {
    HIGH(R.string.res_high, 1920, R.string.res_high_desc),
    BALANCED(R.string.res_balanced, 1280, R.string.res_balanced_desc),
    LOW(R.string.res_low, 960, R.string.res_low_desc),
    ;

    companion object {
        fun fromName(name: String?): GuestResolution = entries.firstOrNull { it.name == name } ?: BALANCED
    }
}
