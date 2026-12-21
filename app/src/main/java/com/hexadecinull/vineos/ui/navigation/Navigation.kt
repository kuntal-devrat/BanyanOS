package com.hexadecinull.vineos.ui.navigation

import androidx.annotation.StringRes
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Storage
import androidx.compose.material.icons.outlined.Home
import androidx.compose.material.icons.outlined.Settings
import androidx.compose.material.icons.outlined.Storage
import androidx.compose.ui.graphics.vector.ImageVector
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.ui.screens.LegalDoc

/** Every destination with its route, and a createRoute helper where a route has arguments. */
sealed class Screen(val route: String) {
    data object Home : Screen("home")
    data object ROMs : Screen("roms")
    data object Settings : Screen("settings")

    data object Onboarding : Screen("onboarding")
    data object SettingsAppearance : Screen("settings/appearance")
    data object SettingsLanguage : Screen("settings/language")
    data object SettingsVm : Screen("settings/vm")
    data object SettingsDisplay : Screen("settings/display")
    data object SettingsEngine : Screen("settings/engine")
    data object SettingsDeveloper : Screen("settings/developer")
    data object Terminal : Screen("terminal")
    data object Logs : Screen("logs")
    data object DebugSettings : Screen("debug_settings")

    data object InstanceDetail : Screen("instance/{instanceId}") {
        fun createRoute(instanceId: String) = "instance/$instanceId"
    }

    data object InstanceSettings : Screen("instance_settings/{instanceId}") {
        fun createRoute(instanceId: String) = "instance_settings/$instanceId"
    }

    data object ROMDetail : Screen("rom/{romId}") {
        fun createRoute(romId: String) = "rom/$romId"
    }

    data object CreateInstance : Screen("create_instance/{romId}") {
        fun createRoute(romId: String) = "create_instance/$romId"
    }

    data object VMDisplay : Screen("vm_display/{instanceId}") {
        fun createRoute(instanceId: String) = "vm_display/$instanceId"
    }

    data object AppShortcuts : Screen("app_shortcuts")
    data object About : Screen("about")
    data object AboutMore : Screen("about/more")
    data object Licenses : Screen("licenses")

    data object LicenseDetail : Screen("license/{libraryIndex}") {
        fun createRoute(libraryIndex: Int) = "license/$libraryIndex"
    }

    data object Legal : Screen("legal/{doc}") {
        fun createRoute(doc: LegalDoc) = "legal/${doc.name}"
    }
}

/** One tab of the bottom bar. */
data class BottomNavItem(val screen: Screen, @StringRes val labelRes: Int, val selectedIcon: ImageVector, val unselectedIcon: ImageVector)

val bottomNavItems = listOf(
    BottomNavItem(Screen.Home, R.string.nav_instances, Icons.Filled.Home, Icons.Outlined.Home),
    BottomNavItem(Screen.ROMs, R.string.nav_roms, Icons.Filled.Storage, Icons.Outlined.Storage),
    BottomNavItem(Screen.Settings, R.string.nav_settings, Icons.Filled.Settings, Icons.Outlined.Settings),
)
