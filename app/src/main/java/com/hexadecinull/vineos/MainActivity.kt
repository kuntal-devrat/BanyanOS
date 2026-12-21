package com.hexadecinull.vineos

import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.view.WindowManager
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.ScaffoldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.stringResource
import androidx.hilt.lifecycle.viewmodel.compose.hiltViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.lifecycleScope
import androidx.navigation.NavController
import androidx.navigation.NavDestination.Companion.hierarchy
import androidx.navigation.NavGraph.Companion.findStartDestination
import androidx.navigation.compose.NavHost
import androidx.navigation.compose.composable
import androidx.navigation.compose.currentBackStackEntryAsState
import androidx.navigation.compose.rememberNavController
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.domain.shortcuts.ShortcutLauncher
import com.hexadecinull.vineos.domain.shortcuts.ShortcutTarget
import com.hexadecinull.vineos.ui.debug.debugDestinations
import com.hexadecinull.vineos.ui.navigation.Screen
import com.hexadecinull.vineos.ui.navigation.bottomNavItems
import com.hexadecinull.vineos.ui.onboarding.ONBOARDING_CURRENT_VERSION
import com.hexadecinull.vineos.ui.screens.AboutMoreScreen
import com.hexadecinull.vineos.ui.screens.AboutScreen
import com.hexadecinull.vineos.ui.screens.AppShortcutsScreen
import com.hexadecinull.vineos.ui.screens.AppearanceSettingsScreen
import com.hexadecinull.vineos.ui.screens.CreateInstanceScreen
import com.hexadecinull.vineos.ui.screens.DeveloperSettingsScreen
import com.hexadecinull.vineos.ui.screens.DisplaySettingsScreen
import com.hexadecinull.vineos.ui.screens.EngineSettingsScreen
import com.hexadecinull.vineos.ui.screens.HomeScreen
import com.hexadecinull.vineos.ui.screens.InstanceDetailScreen
import com.hexadecinull.vineos.ui.screens.InstanceSettingsScreen
import com.hexadecinull.vineos.ui.screens.LanguageSettingsScreen
import com.hexadecinull.vineos.ui.screens.LegalDoc
import com.hexadecinull.vineos.ui.screens.LegalScreen
import com.hexadecinull.vineos.ui.screens.LicenseDetailScreen
import com.hexadecinull.vineos.ui.screens.LicensesScreen
import com.hexadecinull.vineos.ui.screens.LogsScreen
import com.hexadecinull.vineos.ui.screens.OnboardingScreen
import com.hexadecinull.vineos.ui.screens.ROMDetailScreen
import com.hexadecinull.vineos.ui.screens.ROMsScreen
import com.hexadecinull.vineos.ui.screens.SettingsActions
import com.hexadecinull.vineos.ui.screens.SettingsScreen
import com.hexadecinull.vineos.ui.screens.SettingsUpdate
import com.hexadecinull.vineos.ui.screens.TerminalScreen
import com.hexadecinull.vineos.ui.screens.VMDisplayScreen
import com.hexadecinull.vineos.ui.screens.VmSettingsScreen
import com.hexadecinull.vineos.ui.theme.VineOSTheme
import com.hexadecinull.vineos.ui.theme.rememberMotion
import com.hexadecinull.vineos.ui.theme.vineEnter
import com.hexadecinull.vineos.ui.theme.vineExit
import com.hexadecinull.vineos.ui.theme.vinePopEnter
import com.hexadecinull.vineos.ui.theme.vinePopExit
import com.hexadecinull.vineos.ui.viewmodel.HomeViewModel
import com.hexadecinull.vineos.ui.viewmodel.ROMsViewModel
import com.hexadecinull.vineos.ui.viewmodel.SettingsViewModel
import com.hexadecinull.vineos.util.LocaleHelper
import dagger.hilt.android.AndroidEntryPoint
import javax.inject.Inject
import kotlinx.coroutines.launch

private const val NAV_ICON_SELECTED_SCALE = 1.12f

/** The single activity: applies the saved language, turns shortcut intents into a route, hosts the Compose navigation. */
@AndroidEntryPoint
class MainActivity : ComponentActivity() {
    @Inject lateinit var shortcutLauncher: ShortcutLauncher

    private var pendingRoute by mutableStateOf<String?>(null)

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleHelper.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (savedInstanceState == null) handleShortcutIntent(intent)
        setContent {
            val settingsVm: SettingsViewModel = hiltViewModel()
            val loaded by settingsVm.settings.collectAsStateWithLifecycle()
            val settings = loaded

            LaunchedEffect(settings?.keepScreenOn) {
                if (settings?.keepScreenOn != false) {
                    window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                } else {
                    window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                }
            }

            val effective = settings ?: AppSettings()
            VineOSTheme(effective) {
                if (settings == null) {
                    Box(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background))
                } else {
                    VineOSApp(
                        settings = settings,
                        update = settingsVm::update,
                        pendingRoute = pendingRoute,
                        onRouteHandled = { pendingRoute = null },
                    )
                }
            }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        handleShortcutIntent(intent)
    }

    private fun handleShortcutIntent(intent: Intent?) {
        if (intent?.action != ShortcutTarget.ACTION_LAUNCH_APP) return
        val target = ShortcutTarget.fromExtras(
            intent.getStringExtra(ShortcutTarget.EXTRA_INSTANCE_ID),
            intent.getStringExtra(ShortcutTarget.EXTRA_PACKAGE),
        ) ?: return
        lifecycleScope.launch {
            val route = shortcutLauncher.prepare(target)
            if (route != null) {
                pendingRoute = route
            } else {
                Toast.makeText(this@MainActivity, getString(R.string.shortcut_missing_instance), Toast.LENGTH_LONG).show()
            }
        }
    }
}

/** Root composable: theme, navigation graph and bottom bar. [pendingRoute] is a shortcut deep link, reported handled once. */
@Composable
fun VineOSApp(settings: AppSettings, update: SettingsUpdate, pendingRoute: String?, onRouteHandled: () -> Unit) {
    val navController = rememberNavController()
    val backStackEntry by navController.currentBackStackEntryAsState()
    val motion = rememberMotion()
    val startDestination = remember {
        if (settings.onboardingVersion >=
            ONBOARDING_CURRENT_VERSION
        ) {
            Screen.Home.route
        } else {
            Screen.Onboarding.route
        }
    }
    val currentRoute = backStackEntry?.destination?.route
    val immersive = currentRoute == Screen.VMDisplay.route || currentRoute == Screen.Onboarding.route

    LaunchedEffect(pendingRoute) {
        val route = pendingRoute ?: return@LaunchedEffect
        navController.navigate(route) { launchSingleTop = true }
        onRouteHandled()
    }

    Scaffold(
        modifier = Modifier.fillMaxSize(),
        contentWindowInsets = if (immersive) {
            WindowInsets(0, 0, 0, 0)
        } else {
            ScaffoldDefaults.contentWindowInsets.only(WindowInsetsSides.Horizontal + WindowInsetsSides.Bottom)
        },
        bottomBar = { VineBottomNavBar(navController, settings.haptics) },
    ) { innerPadding ->
        NavHost(
            navController = navController,
            startDestination = startDestination,
            modifier = Modifier
                .padding(innerPadding)
                .consumeWindowInsets(innerPadding),
            enterTransition = { vineEnter(motion) },
            exitTransition = { vineExit(motion) },
            popEnterTransition = { vinePopEnter(motion) },
            popExitTransition = { vinePopExit(motion) },
            // System back runs through the predictive transitions, whose library default is a scale-out that shrinks the screen
            predictivePopEnterTransition = { vinePopEnter(motion) },
            predictivePopExitTransition = { vinePopExit(motion) },
        ) {
            composable(Screen.Onboarding.route) {
                OnboardingScreen(
                    settings = settings,
                    update = update,
                    onOpenAgreement = { navController.navigate(Screen.Legal.createRoute(LegalDoc.AGREEMENT)) },
                    onOpenPrivacy = { navController.navigate(Screen.Legal.createRoute(LegalDoc.PRIVACY)) },
                    onFinished = {
                        navController.navigate(Screen.Home.route) {
                            popUpTo(Screen.Onboarding.route) { inclusive = true }
                        }
                    },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.Home.route) {
                val vm: HomeViewModel = hiltViewModel()
                val uiState by vm.uiState.collectAsStateWithLifecycle()
                HomeScreen(
                    instances = uiState.instances,
                    onLaunchInstance = { instance ->
                        vm.launchInstance(instance)
                        navController.navigate(Screen.VMDisplay.createRoute(instance.id))
                    },
                    onOpenInstance = { instance ->
                        navController.navigate(Screen.VMDisplay.createRoute(instance.id))
                    },
                    onStopInstance = vm::stopInstance,
                    onInstanceDetail = { navController.navigate(Screen.InstanceDetail.createRoute(it.id)) },
                    onDeleteInstance = vm::deleteInstance,
                    onInstanceSettings = { navController.navigate(Screen.InstanceSettings.createRoute(it.id)) },
                    onCreateInstance = { navController.navigate(Screen.CreateInstance.createRoute("auto")) },
                    technicalInfo = settings.showTechnicalInfo,
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.ROMs.route) {
                val vm: ROMsViewModel = hiltViewModel()
                val uiState by vm.uiState.collectAsStateWithLifecycle()
                val importError by vm.importError.collectAsStateWithLifecycle()
                ROMsScreen(
                    roms = uiState.roms,
                    downloadProgress = uiState.downloadProgress,
                    onDownloadROM = vm::download,
                    onDeleteROM = vm::delete,
                    onROMDetail = { navController.navigate(Screen.ROMDetail.createRoute(it.id)) },
                    onImportRom = vm::importLocalRom,
                    importError = importError,
                    onImportErrorShown = vm::clearImportError,
                    isLoading = uiState.isLoading,
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.Settings.route) {
                SettingsScreen(
                    settings = settings,
                    actions = SettingsActions(
                        onAppearance = { navController.navigate(Screen.SettingsAppearance.route) },
                        onLanguage = { navController.navigate(Screen.SettingsLanguage.route) },
                        onVm = { navController.navigate(Screen.SettingsVm.route) },
                        onDisplay = { navController.navigate(Screen.SettingsDisplay.route) },
                        onEngine = { navController.navigate(Screen.SettingsEngine.route) },
                        onDeveloper = { navController.navigate(Screen.SettingsDeveloper.route) },
                        onShortcuts = { navController.navigate(Screen.AppShortcuts.route) },
                        onTerminal = { navController.navigate(Screen.Terminal.route) },
                        onLogs = { navController.navigate(Screen.Logs.route) },
                        onDebug = { navController.navigate(Screen.DebugSettings.route) },
                        onAbout = { navController.navigate(Screen.About.route) },
                    ),
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.SettingsAppearance.route) {
                AppearanceSettingsScreen(settings, update, { navController.popBackStack() }, Modifier.fillMaxSize())
            }
            composable(Screen.SettingsLanguage.route) {
                LanguageSettingsScreen(settings, update, { navController.popBackStack() }, Modifier.fillMaxSize())
            }
            composable(Screen.SettingsVm.route) {
                VmSettingsScreen(settings, update, { navController.popBackStack() }, Modifier.fillMaxSize())
            }
            composable(Screen.SettingsDisplay.route) {
                DisplaySettingsScreen(settings, update, { navController.popBackStack() }, Modifier.fillMaxSize())
            }
            composable(Screen.SettingsEngine.route) {
                EngineSettingsScreen(settings, update, { navController.popBackStack() }, Modifier.fillMaxSize())
            }
            composable(Screen.SettingsDeveloper.route) {
                DeveloperSettingsScreen(settings, update, { navController.popBackStack() }, Modifier.fillMaxSize())
            }
            composable(Screen.Terminal.route) {
                TerminalScreen(onBack = { navController.popBackStack() }, modifier = Modifier.fillMaxSize())
            }
            composable(Screen.Logs.route) {
                LogsScreen(onBack = { navController.popBackStack() }, modifier = Modifier.fillMaxSize())
            }

            composable(Screen.AppShortcuts.route) {
                AppShortcutsScreen(onBack = { navController.popBackStack() }, modifier = Modifier.fillMaxSize())
            }

            composable(Screen.About.route) {
                AboutScreen(
                    onBack = { navController.popBackStack() },
                    onMore = { navController.navigate(Screen.AboutMore.route) },
                    onLicenses = { navController.navigate(Screen.Licenses.route) },
                    onAgreement = { navController.navigate(Screen.Legal.createRoute(LegalDoc.AGREEMENT)) },
                    onPrivacy = { navController.navigate(Screen.Legal.createRoute(LegalDoc.PRIVACY)) },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.AboutMore.route) {
                AboutMoreScreen(
                    onBack = { navController.popBackStack() },
                    onLicenses = { navController.navigate(Screen.Licenses.route) },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.Legal.route) { back ->
                LegalScreen(
                    doc = LegalDoc.fromName(back.arguments?.getString("doc")),
                    onBack = { navController.popBackStack() },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.Licenses.route) {
                LicensesScreen(
                    onBack = { navController.popBackStack() },
                    onLibraryClick = { navController.navigate(Screen.LicenseDetail.createRoute(it)) },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.LicenseDetail.route) { back ->
                val index = back.arguments?.getString("libraryIndex")?.toIntOrNull() ?: return@composable
                LicenseDetailScreen(libraryIndex = index, onBack = { navController.popBackStack() }, modifier = Modifier.fillMaxSize())
            }

            composable(Screen.VMDisplay.route) { back ->
                val id = back.arguments?.getString("instanceId") ?: return@composable
                VMDisplayScreen(
                    instanceId = id,
                    onBack = { navController.popBackStack() },
                    onOpenLogs = { navController.navigate(Screen.Logs.route) },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.InstanceDetail.route) { back ->
                val id = back.arguments?.getString("instanceId") ?: return@composable
                InstanceDetailScreen(
                    instanceId = id,
                    onBack = { navController.popBackStack() },
                    onLaunch = { navController.navigate(Screen.VMDisplay.createRoute(it)) },
                    onDeleted = { navController.popBackStack() },
                    onSettings = { navController.navigate(Screen.InstanceSettings.createRoute(it)) },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.InstanceSettings.route) { back ->
                val id = back.arguments?.getString("instanceId") ?: return@composable
                InstanceSettingsScreen(
                    instanceId = id,
                    global = settings,
                    onBack = { navController.popBackStack() },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.ROMDetail.route) { back ->
                val id = back.arguments?.getString("romId") ?: return@composable
                ROMDetailScreen(
                    romId = id,
                    onBack = { navController.popBackStack() },
                    onCreateInstance = { navController.navigate(Screen.CreateInstance.createRoute(it)) },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            composable(Screen.CreateInstance.route) { back ->
                val id = back.arguments?.getString("romId") ?: return@composable
                CreateInstanceScreen(
                    romId = id,
                    onBack = { navController.popBackStack() },
                    onCreated = {
                        navController.navigate(Screen.Home.route) {
                            popUpTo(Screen.Home.route) { inclusive = true }
                        }
                    },
                    onOpenRoms = {
                        navController.navigate(Screen.ROMs.route) {
                            popUpTo(navController.graph.findStartDestination().id) { saveState = true }
                            launchSingleTop = true
                            restoreState = true
                        }
                    },
                    modifier = Modifier.fillMaxSize(),
                )
            }

            debugDestinations(navController)
        }
    }
}

@Composable
private fun VineBottomNavBar(navController: NavController, haptics: Boolean) {
    val navBackStackEntry by navController.currentBackStackEntryAsState()
    val current = navBackStackEntry?.destination
    val haptic = LocalHapticFeedback.current
    val motion = rememberMotion()
    val showBar = bottomNavItems.any { item -> current?.hierarchy?.any { it.route == item.screen.route } == true }

    AnimatedVisibility(
        visible = showBar,
        enter = slideInVertically(motion.tweenSpec(360)) { it } + fadeIn(motion.tweenSpec(240)),
        exit = slideOutVertically(motion.tweenSpec(260)) { it } + fadeOut(motion.tweenSpec(160)),
    ) {
        NavigationBar(containerColor = MaterialTheme.colorScheme.surfaceContainer) {
            bottomNavItems.forEach { item ->
                val selected = current?.hierarchy?.any { it.route == item.screen.route } == true
                val label = stringResource(item.labelRes)
                NavigationBarItem(
                    icon = {
                        val target = if (selected) NAV_ICON_SELECTED_SCALE else 1f
                        val lift by animateFloatAsState(target, motion.springSpec(), label = "navIcon")
                        Icon(
                            if (selected) item.selectedIcon else item.unselectedIcon,
                            label,
                            Modifier.graphicsLayer {
                                scaleX = lift
                                scaleY = lift
                            },
                        )
                    },
                    label = { Text(label) },
                    selected = selected,
                    onClick = {
                        if (haptics && !selected) haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        navController.navigate(item.screen.route) {
                            popUpTo(navController.graph.findStartDestination().id) { saveState = true }
                            launchSingleTop = true
                            restoreState = true
                        }
                    },
                )
            }
        }
    }
}
