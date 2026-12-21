package com.hexadecinull.vineos.ui.debug

import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.ui.Modifier
import androidx.navigation.NavController
import androidx.navigation.NavGraphBuilder
import androidx.navigation.compose.composable
import com.hexadecinull.vineos.ui.navigation.Screen

fun NavGraphBuilder.debugDestinations(navController: NavController) {
    composable(Screen.DebugSettings.route) {
        DebugSettingsScreen(onBack = { navController.popBackStack() }, modifier = Modifier.fillMaxSize())
    }
}
