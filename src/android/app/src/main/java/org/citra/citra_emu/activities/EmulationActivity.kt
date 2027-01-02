// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

package org.citra.citra_emu.activities

import android.Manifest.permission
import android.annotation.SuppressLint
import android.content.Intent
import android.content.pm.ActivityInfo
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Window
import android.view.WindowManager
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.appcompat.app.AppCompatActivity
import androidx.core.net.toUri
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.fragment.app.Fragment
import androidx.fragment.app.FragmentManager
import androidx.lifecycle.lifecycleScope
import androidx.navigation.NavOptions
import androidx.navigation.fragment.NavHostFragment
import androidx.preference.PreferenceManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R
import org.citra.citra_emu.adapters.GameAdapter
import org.citra.citra_emu.camera.StillImageCameraHelper.onFilePickerResult
import org.citra.citra_emu.contracts.OpenFileResultContract
import org.citra.citra_emu.databinding.ActivityEmulationBinding
import org.citra.citra_emu.dialogs.NetPlayDialog
import org.citra.citra_emu.display.ScreenAdjustmentUtil
import org.citra.citra_emu.display.ScreenBrightness
import org.citra.citra_emu.display.SecondaryDisplay
import org.citra.citra_emu.features.cheats.ui.CheatsActivity
import org.citra.citra_emu.features.input.GamepadEventHandler
import org.citra.citra_emu.features.input.GamepadHelper
import org.citra.citra_emu.features.settings.model.BooleanSetting
import org.citra.citra_emu.features.settings.model.CitraSettings
import org.citra.citra_emu.features.settings.model.IntSetting
import org.citra.citra_emu.features.settings.model.StringSetting
import org.citra.citra_emu.features.settings.model.TextureFilter
import org.citra.citra_emu.features.settings.ui.SettingsActivity
import org.citra.citra_emu.features.settings.ui.SettingsFragmentPresenter
import org.citra.citra_emu.features.settings.utils.SettingsFile
import org.citra.citra_emu.features.updatechecker.UpdateChecker
import org.citra.citra_emu.fragments.EmulationFragment
import org.citra.citra_emu.fragments.MessageDialogFragment
import org.citra.citra_emu.fragments.UpdateDialogFragment
import org.citra.citra_emu.model.Game
import org.citra.citra_emu.ui.main.MainActivity
import org.citra.citra_emu.utils.ArticLoad
import org.citra.citra_emu.utils.BatteryWatcher
import org.citra.citra_emu.utils.BuildUtil
import org.citra.citra_emu.utils.BundledMods
import org.citra.citra_emu.utils.CitraDirectoryUtils
import org.citra.citra_emu.utils.DirectoryInitialization
import org.citra.citra_emu.utils.EmulationLifecycleUtil
import org.citra.citra_emu.utils.EmulationMenuSettings
import org.citra.citra_emu.utils.FileBrowserHelper
import org.citra.citra_emu.utils.GameHelper
import org.citra.citra_emu.utils.HomeMenu
import org.citra.citra_emu.utils.HomeMenuPictures
import org.citra.citra_emu.utils.HomeState
import org.citra.citra_emu.utils.Homebrew
import org.citra.citra_emu.utils.Log
import org.citra.citra_emu.utils.NetPlayManager
import org.citra.citra_emu.utils.PermissionsHandler
import org.citra.citra_emu.utils.Pretendo
import org.citra.citra_emu.utils.RefreshRateUtil
import org.citra.citra_emu.utils.ThemeUtil
import org.citra.citra_emu.utils.TurboHelper
import org.citra.citra_emu.utils.UpdateDot
import org.citra.citra_emu.viewmodel.EmulationViewModel

class EmulationActivity : AppCompatActivity() {
    var isActivityRecreated = false
    val emulationViewModel: EmulationViewModel by viewModels()
    private lateinit var binding: ActivityEmulationBinding
    private lateinit var screenAdjustmentUtil: ScreenAdjustmentUtil
    private lateinit var gamepadEventHandler: GamepadEventHandler
    lateinit var secondaryDisplayManager: SecondaryDisplay

    /** Claudhar: the 3DS HOME Menu is being closed as the app's main menu. UI thread. */
    var closesApp = false

    private val onShutdown = Runnable {
        if (intent.getBooleanExtra("launchedFromShortcut", false) || closesApp) {
            finishAffinity()
        } else {
            leaveGame() // Claudhar: back to the 3DS HOME Menu if the game was started there
        }
    }

    private val emulationFragment: EmulationFragment
        get() {
            val navHostFragment =
                supportFragmentManager.findFragmentById(R.id.fragment_container) as NavHostFragment
            return navHostFragment.getChildFragmentManager().fragments.last() as EmulationFragment
        }

    private var isRotationBlocked: Boolean = true
    private var isEmulationRunning: Boolean = false
    private var isEmulationReady: Boolean = false

    // Claudhar: the display rate the game uses, 60 Hz or its frame-rate mod's (see
    // applyRefreshRate)
    private var gameHz = 60f

    private fun ensureUserDirectoryReady(): Boolean {
        if (DirectoryInitialization.areCitraDirectoriesReady()) return true
        CitraDirectoryUtils.attemptAutomaticUpdateDirectory() // Lime3DS -> Azahar
        if (CitraDirectoryUtils.needToUpdateManually()) return false
        if (!PermissionsHandler.hasWriteAccess(applicationContext)) return false
        return DirectoryInitialization.start() ==
            DirectoryInitialization.DirectoryInitializationState.CITRA_DIRECTORIES_INITIALIZED
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        requestWindowFeature(Window.FEATURE_NO_TITLE)

        RefreshRateUtil.enforceRefreshRate(this, sixtyHz = true)

        ThemeUtil.setTheme(this)

        if (!ensureUserDirectoryReady()) {
            super.onCreate(null) // null: don't restore fragments into an activity we're killing
            secondaryDisplayManager = SecondaryDisplay(this)
            startActivity(
                Intent(this, MainActivity::class.java).apply {
                    addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK or Intent.FLAG_ACTIVITY_NEW_TASK)
                }
            )
            finish()
            return
        }

        screenAdjustmentUtil = ScreenAdjustmentUtil(this, windowManager)

        // Block orientation until emulation is ready to prevent unneccesary
        // surface recreation until the renderer is ready.
        isRotationBlocked = true
        requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_LOCKED

        super.onCreate(savedInstanceState)
        lifecycle.addObserver(BatteryWatcher(this)) // Claudhar: for the 3DS's battery icon

        isActivityRecreated = savedInstanceState != null
        if (!isActivityRecreated) processGame = null

        processGame = processGame ?: GameHelper.getGameFromIntent(this, intent)
        val game = processGame

        loadGameSettings(game)

        secondaryDisplayManager = SecondaryDisplay(this)
        secondaryDisplayManager.updateDisplay()

        NativeLibrary.initMultiplayer()

        binding = ActivityEmulationBinding.inflate(layoutInflater)
        gamepadEventHandler = GamepadEventHandler(screenAdjustmentUtil, this)
        setContentView(binding.root)

        val navHostFragment =
            supportFragmentManager.findFragmentById(R.id.fragment_container) as NavHostFragment
        val navController = navHostFragment.navController
        navController.setGraph(R.navigation.emulation_navigation, intent.extras)

        // Set these options now so that the SurfaceView the game renders into is the right size.
        enableFullscreenImmersive()

        // Override Citra core INI with the one set by our in game menu
        val displayRotation = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            display.rotation
        } else {
            @Suppress("DEPRECATION")
            windowManager.defaultDisplay.rotation
        }
        NativeLibrary.swapScreens(
            EmulationMenuSettings.swapScreens,
            displayRotation
        )

        EmulationLifecycleUtil.addShutdownHook(onShutdown)

        isEmulationRunning = true
        instance = this

        applyOrientationSettings() // Check for orientation settings at startup

        // TODO: all 3dsx homebrew will have titleId = 0, so make this use something different
        if (game != null && game.titleId != 0L) NativeLibrary.playTimeManagerStart(game.titleId)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        val launchUri = GameHelper.getLaunchUri(intent)
        // Claudhar: the 3DS HOME Menu starts anew after its games or the GPU driver changed
        if (!intent.getBooleanExtra(HomeMenu.EXTRA_RESTART, false) &&
            launchUri != null && launchUri != Uri.EMPTY &&
            launchUri == GameHelper.getLaunchUri(this.intent)
        ) {
            val requestedSlot = intent.getIntExtra("loadStateSlot", -1)
            if (requestedSlot >= 0) {
                val force = NativeLibrary.consumeStartupLoadStateForce()
                Log.info(
                    "[EmulationActivity] Loading save state slot $requestedSlot on running game" +
                        if (force) " (risk acknowledged)" else ""
                )
                if (force) {
                    NativeLibrary.loadStateForce(requestedSlot)
                } else {
                    NativeLibrary.loadState(requestedSlot)
                }
                return
            }
            Log.info("[EmulationActivity] Ignoring relaunch of the running game")
            return
        }
        setIntent(intent)

        NativeLibrary.stopEmulation()
        NativeLibrary.playTimeManagerStop()

        isEmulationReady = false
        isRotationBlocked = true
        requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_LOCKED
        emulationViewModel.setEmulationStarted(false)

        processGame = GameHelper.getGameFromIntent(this, intent)
        val game = processGame
        loadGameSettings(game)

        if (game != null && game.titleId != 0L) {
            NativeLibrary.playTimeManagerStart(game.titleId)
        }

        enableFullscreenImmersive()

        val navHostFragment =
            supportFragmentManager.findFragmentById(R.id.fragment_container) as NavHostFragment
        navHostFragment.navController.navigate(
            R.id.emulationFragment,
            intent.extras,
            NavOptions.Builder().setPopUpTo(R.id.emulationFragment, true).build()
        )
        isEmulationRunning = true
        instance = this
    }

    private fun loadGameSettings(game: Game?) {
        if (!CitraSettings.defaultsSynced) {
            CitraSettings.syncDefaultsToNative()
            NativeLibrary.reloadSettings()
        }

        // load global settings from file if this is a fresh launch from a launcher
        if (CitraSettings.activeSettings.getAllGlobal().isEmpty()) {
            SettingsFile.loadGlobalSettings(CitraSettings.activeSettings)
        }
        // (a game started straight from a launcher never passes the main screen: here too,
        // before the game's own settings are read and before the core reads any for it)
        SettingsFile.resetNativeExecutionOnce(CitraSettings.activeSettings)
        val gameId = if (game == null ||
            game.titleId == 0L
        ) {
            null
        } else {
            String.format("%016X", game.titleId)
        }

        // if activeSettings already matches our current game, skip this
        if (CitraSettings.activeSettings.gameId != gameId) {
            CitraSettings.activeSettings.changeToGlobalContext()
            GamepadHelper.migrateGamepadSharedPrefsToActiveSettings()
            if (gameId != null) {
                CitraSettings.activeSettings.gameId = gameId
                SettingsFile.loadCustomSettings(
                    CitraSettings.activeSettings,
                    gameId
                )
            }
        }

        if (CitraSettings.activeSettings.get(IntSetting.TEXTURE_FILTER) ==
            TextureFilter.ANIME4K.int
        ) {
            // The renderer has no such filter. Written as a global setting if the texture
            // filter is one, as this game's own if it is that.
            CitraSettings.activeSettings.setByCurrentState(
                IntSetting.TEXTURE_FILTER,
                TextureFilter.NOFILTER.int
            )
            SettingsFile.saveSetting(IntSetting.TEXTURE_FILTER, CitraSettings.activeSettings)
            NativeLibrary.reloadSettings()
            showAnime4kDialog()
        }

        // The display at the emulated one's rate: 60 Hz as set in onCreate, 120 Hz where the
        // game's built-in frame-rate mod has the emulated display refresh twice as often: left
        // at 60 Hz, a 120 Hz screen showed only every other image
        val chosen = BundledMods.chosen(
            this,
            gameId,
            CitraSettings.activeSettings.get(StringSetting.FPS_MOD)
        )
        // Claudhar: Automatic Frame-Rate Mods. With none of the game's frame-rate mods chosen for
        // it, the fastest the screen can show, which the core uses if it fits the game's version.
        // Told to the core for every game started, so no pick outlives its game.
        val automatic = if (CitraSettings.activeSettings.get(BooleanSetting.AUTO_FPS_MODS) &&
            chosen.none { !it.addon && !it.wide }
        ) {
            BundledMods.automatic(this, gameId, BundledMods.screenDoes120Hz(this))
        } else {
            null
        }
        NativeLibrary.setAutomaticFpsMod(game?.titleId ?: 0L, automatic?.id ?: "")
        val mods = chosen + listOfNotNull(automatic)
        gameHz = 60f * (mods.maxOfOrNull { it.refresh } ?: 1)
        val isMenu = game?.let { HomeMenu.isMenu(it.path) } == true
        applyRefreshRate(isMenu)
        if (isMenu) {
            UpdateDot.refresh(applicationContext)
        }
    }

    // Claudhar: Fastest Refresh Rate in Turbo. On the UI thread, when the game starts and
    // whenever turbo goes on or off (TurboHelper): the display's fastest mode while turbo is on
    // with the setting on, otherwise the rate the game uses (gameHz). In the 3DS HOME Menu
    // (`inMenu`) it is the fastest mode as well: Android 13 was seen on an AYN Thor to hand
    // pictures to both displays at the first one's rate, so that at 60 Hz there a touch on the
    // second one was answered up to 8 ms later, though that display ran at 120 Hz. Android
    // switches the mode at the window's next layout; the renderer makes its swapchains anew for
    // the new rate.
    fun applyRefreshRate(inMenu: Boolean = HomeMenu.isRunning) {
        val turbo = TurboHelper.isTurboSpeedEnabled() &&
            CitraSettings.activeSettings.get(BooleanSetting.TURBO_REFRESH)
        // (Above every display's rate: the mode nearest to it is the fastest there is)
        RefreshRateUtil.enforceRefreshRate(this, hz = if (turbo || inMenu) FASTEST_HZ else gameHz)
    }

    // On some devices, the system bars will not disappear on first boot or after some
    // rotations. Here we set full screen immersive repeatedly in onResume and in
    // onWindowFocusChanged to prevent the unwanted status bar state.
    override fun onResume() {
        enableFullscreenImmersive()
        RefreshRateUtil.reportDisplayRefreshInfo(this)
        if (isEmulationReady) {
            // If emulation is ready then unblock rotation
            isRotationBlocked = false
            applyOrientationSettings()
            emulationViewModel.setEmulationStarted(true)
        } else {
            if (!isRotationBlocked) {
                applyOrientationSettings()
            }
        }
        super.onResume()
        onHomeMenuPageLeft() // Claudhar
        ScreenBrightness.onResume(this) // Claudhar
    }

    /** Claudhar: whether the game was started in the 3DS HOME Menu, which it then returns to. */
    val isFromHomeMenu: Boolean
        get() = intent.getBooleanExtra(HomeMenu.EXTRA_FROM_MENU, false)

    /**
     * Claudhar: the game has ended or is closed. One started in the 3DS HOME Menu returns there;
     * any other closes this screen as before. UI thread.
     */
    fun leaveGame() {
        if (!isFromHomeMenu || closesApp || !startHomeMenu()) {
            finish()
        }
    }

    /** Claudhar: starts the 3DS HOME Menu in place of what runs; false without its files. */
    private fun startHomeMenu(): Boolean {
        val menu = HomeMenu.game() ?: return false
        HomeMenu.openPage = null
        startActivity(
            HomeMenu.launchIntent(this, menu).putExtra(HomeMenu.EXTRA_RESTART, true)
        )
        return true
    }

    /**
     * Claudhar: a press of the HOME button. In a game started in the 3DS HOME Menu it saves the
     * game's state, pauses it and opens the menu beside it, or asks before it closes the game,
     * where pausing is off. Elsewhere, and in the menu, it is the emulated console's, as before
     * (false). UI thread.
     */
    fun onHomeButton(): Boolean {
        if (!isFromHomeMenu || HomeMenu.beside != HomeMenu.Beside.NO) {
            return false
        }
        val settings = CitraSettings.activeSettings
        // (The console's own settings are not left half-way behind the menu)
        if (!settings.getGlobalOrDefault(BooleanSetting.HOME_MENU_PAUSE) ||
            processGame?.let { HomeMenu.isConsoleSettings(it.path) } == true
        ) {
            emulationFragment.confirmReturnToHomeMenu()
            return true
        }
        if (SystemClock.elapsedRealtime() - homePressedAt < HOME_AGAIN_MS) {
            return true // The first press is still being carried out
        }
        homePressedAt = SystemClock.elapsedRealtime()
        val saveState = settings.getGlobalOrDefault(BooleanSetting.HOME_MENU_AUTO_STATE)
        if (saveState) {
            HomeState.saved(this, NativeLibrary.getRunningTitleId())
        }
        NativeLibrary.homeMenuPauseGame(saveState)
        return true
    }

    private var homePressedAt = 0L

    /** Claudhar: what became of a press of HOME, or of the game beside the menu. UI thread. */
    private fun onHomeMenuBeside(page: HomeMenu.Page) {
        Log.info("[EmulationActivity] HOME Menu beside the game: $page")
        HomeMenu.changeBeside(
            when (page) {
                HomeMenu.Page.GAME_PAUSED -> HomeMenu.Beside.GAME_PAUSED
                HomeMenu.Page.GAME_CLOSED -> HomeMenu.Beside.GAME_CLOSED
                else -> HomeMenu.Beside.NO
            }
        )
        when (page) {
            HomeMenu.Page.GAME_PAUSED -> TurboHelper.onGamePaused()
            HomeMenu.Page.GAME_RESUMED -> TurboHelper.onGameResumed()
            else -> {} // Turbo is off by now, or the game never left
        }
        when (page) {
            HomeMenu.Page.GAME_KEPT -> {
                homePressedAt = 0L
                showToast(getString(R.string.claudhar_home_menu_kept))
                emulationFragment.confirmReturnToHomeMenu()
                return
            }

            HomeMenu.Page.MENU_FAILED -> {
                showToast(getString(R.string.claudhar_home_menu_failed))
                EmulationLifecycleUtil.closeGame() // Its state was saved; the menu starts alone
                return
            }

            else -> homePressedAt = 0L
        }
        if (page == HomeMenu.Page.GAME_PAUSED) {
            UpdateDot.refresh(applicationContext)
        }
        applyRefreshRate()
        // The menu's screens may have another shape than the game's
        NativeLibrary.updateFramebuffer(NativeLibrary.isPortraitMode())
    }

    /**
     * Claudhar: the 3DS HOME Menu opens [pageValue]. The menu sleeps behind a dialog
     * until it is told that the page is closed; behind the settings it is paused, and started
     * anew after them; the main screen's pages end it. Called on the emulation thread.
     */
    fun onHomeMenuOpen(pageValue: Int, titleId: Long, path: String) {
        val page = HomeMenu.Page.fromInt(pageValue) ?: return
        if (page == HomeMenu.Page.GAME) {
            val game = HomeMenu.findGame(titleId, path)
            runOnUiThread { openGameFromHomeMenu(game) }
            return
        }
        if (page == HomeMenu.Page.READY) {
            // Nimbus and Anemone3DS: the menu lists what was installed when it starts anew
            runOnUiThread { Homebrew.offerOnce(this) { startHomeMenu() } }
            return
        }
        if (page == HomeMenu.Page.BRIGHTNESS) {
            runOnUiThread { ScreenBrightness.set(this, titleId.toInt()) }
            return
        }
        if (page == HomeMenu.Page.PICTURE) {
            lifecycleScope.launch {
                val copied = withContext(Dispatchers.IO) {
                    HomeMenuPictures.copyToDevice(applicationContext, path)
                }
                showToast(
                    getString(
                        if (copied) {
                            R.string.claudhar_home_menu_picture
                        } else {
                            R.string.claudhar_home_menu_picture_failed
                        }
                    )
                )
            }
            return
        }
        runOnUiThread {
            Log.info("[EmulationActivity] HOME Menu opens $page")
            when (page) {
                HomeMenu.Page.SETTINGS -> {
                    HomeMenu.openPage = page
                    SettingsActivity.launch(this, SettingsFile.FILE_NAME_CONFIG)
                }

                HomeMenu.Page.QUICK_SETTINGS -> {
                    HomeMenu.openPage = page
                    SettingsActivity.launch(this, SettingsFragmentPresenter.MENU_QUICK)
                }

                HomeMenu.Page.GPU_DRIVERS, HomeMenu.Page.GAME_LIST -> openMainScreen(page)

                HomeMenu.Page.MIIVERSE_SETUP -> explainMiiverse()

                HomeMenu.Page.MIIVERSE_CHECK -> checkMiiverse()

                HomeMenu.Page.MULTIPLAYER -> NetPlayDialog(this).apply {
                    setOnDismissListener { NativeLibrary.homeMenuPageClosed() }
                }.show()

                HomeMenu.Page.UPDATES -> checkForUpdates()

                HomeMenu.Page.GAME_OPTIONS ->
                    HomeMenu.findGame(titleId, path)?.let { showGameOptions(it) }

                HomeMenu.Page.GAME_PAUSED, HomeMenu.Page.GAME_RESUMED, HomeMenu.Page.GAME_KEPT,
                HomeMenu.Page.GAME_CLOSED, HomeMenu.Page.MENU_FAILED -> onHomeMenuBeside(page)

                HomeMenu.Page.CONSOLE_RESET -> EmulationLifecycleUtil.closeGame()

                HomeMenu.Page.GAME, HomeMenu.Page.BRIGHTNESS, HomeMenu.Page.READY,
                HomeMenu.Page.PICTURE -> {}
            }
        }
    }

    /**
     * Claudhar: Miiverse was opened without Nimbus's patch, and could only fail: tells what it
     * needs and offers to install Nimbus. The menu is woken either way, and starts anew once
     * Nimbus is installed, unless a paused game would be lost. UI thread.
     */
    private fun explainMiiverse() {
        MaterialAlertDialogBuilder(this)
            .setTitle(R.string.claudhar_miiverse)
            .setMessage(R.string.claudhar_miiverse_setup)
            .setPositiveButton(R.string.claudhar_miiverse_install) { _, _ ->
                Homebrew.choose(this) {
                    if (HomeMenu.beside != HomeMenu.Beside.GAME_PAUSED) {
                        startHomeMenu()
                    }
                }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .setOnDismissListener { NativeLibrary.homeMenuPageClosed() }
            .show()
    }

    /**
     * Claudhar: Miiverse was opened and waits: warns of settings Pretendo Network does not work
     * with, then waits for the console's registration with it. Miiverse goes on, or the menu is
     * woken; it starts anew with changed settings, unless a paused game would be lost. UI thread.
     */
    private fun checkMiiverse() {
        val goBack = { NativeLibrary.homeMenuPageClosed() }
        Pretendo.checkSettings(
            this,
            goOn = {
                Pretendo.awaitSignIn(this, { NativeLibrary.homeMenuContinueApplet() }, goBack)
            },
            changed = {
                if (HomeMenu.beside == HomeMenu.Beside.GAME_PAUSED || !startHomeMenu()) {
                    showToast(getString(R.string.claudhar_pretendo_next_start))
                    goBack()
                }
            },
            cancelled = goBack
        )
    }

    /**
     * Claudhar: the 3DS HOME Menu starts [game], which goes on from the state saved on HOME if the
     * user wants; the menu is woken if the question is dismissed. UI thread.
     */
    private fun openGameFromHomeMenu(game: Game?) {
        if (game == null) {
            Toast.makeText(this, R.string.claudhar_home_menu_game_missing, Toast.LENGTH_LONG)
                .show()
            NativeLibrary.homeMenuPageClosed()
            return
        }
        HomeState.ask(
            this,
            game,
            GameAdapter.NO_STATE,
            cancelled = { NativeLibrary.homeMenuPageClosed() }
        ) { slot -> startGameFromHomeMenu(game, slot) }
    }

    /** Claudhar: starts [game] as the games list does, in place of the 3DS HOME Menu. */
    private fun startGameFromHomeMenu(game: Game, slot: Int) {
        PreferenceManager.getDefaultSharedPreferences(applicationContext).edit()
            .putLong(game.keyLastPlayedTime, System.currentTimeMillis())
            .apply()
        startActivity(
            HomeMenu.launchIntent(this, game)
                .putExtra(HomeMenu.EXTRA_FROM_MENU, true)
                // The game that ended beside the menu may be the one picked now
                .putExtra(HomeMenu.EXTRA_RESTART, HomeMenu.beside != HomeMenu.Beside.NO)
                .putExtra("loadStateSlot", slot)
        )
    }

    /**
     * Claudhar: the 3DS HOME Menu's Save-Data Backup shows the pop-up menu that a long press in the
     * games list does, over the menu. The menu starts anew where another cartridge was inserted,
     * which it only looks at then.
     *
     * The menu has opened its own page for that button as well, which nothing is known to prevent:
     * the page closes with the pop-up, by a press of B, and its Back closes the pop-up. UI thread.
     */
    private fun showGameOptions(game: Game) {
        if (gameOptionsShown || isFinishing) {
            return
        }
        gameOptionsShown = true
        val cartridge = HomeMenu.cartridge(this)
        var leaves = false
        var pageClosed = false
        val dialog = GameAdapter(this, layoutInflater, null).showGameOptions(
            game,
            GameAdapter.GameActions(
                start = { picked, slot ->
                    leaves = true
                    startGameFromHomeMenu(picked, slot)
                },
                mods = {
                    leaves = true
                    openMainScreen(HomeMenu.Page.GAME_OPTIONS, it)
                },
                cheats = {
                    startActivity(
                        Intent(this, CheatsActivity::class.java).putExtra("titleId", it.titleId)
                    )
                },
                closed = {
                    gameOptionsShown = false
                    HomeMenu.closeGameOptions = null
                    if (HomeMenu.cartridge(this) != cartridge && !leaves && !isFinishing) {
                        startHomeMenu()
                    } else if (!leaves && !pageClosed && !isFinishing) {
                        pressB()
                    }
                }
            )
        )
        HomeMenu.closeGameOptions = {
            pageClosed = true
            dialog.dismiss()
        }
    }

    private var gameOptionsShown = false

    /** Claudhar: presses the emulated console's B for a few of its frames. UI thread. */
    private fun pressB() {
        val press = { state: Int ->
            NativeLibrary.onGamePadEvent(
                NativeLibrary.TOUCHSCREEN_DEVICE,
                NativeLibrary.ButtonType.BUTTON_B,
                state
            )
        }
        press(NativeLibrary.ButtonState.PRESSED)
        Handler(Looper.getMainLooper()).postDelayed(
            { press(NativeLibrary.ButtonState.RELEASED) },
            B_PRESS_MS
        )
    }

    /**
     * Claudhar: ends the 3DS HOME Menu and shows [page] on the main screen, where B starts the
     * menu anew. The menu does not wait behind it: games can be started from there, the driver
     * can change and games can be added. UI thread.
     */
    private fun openMainScreen(page: HomeMenu.Page, game: Game? = null) {
        HomeMenu.openPage = null
        // (The main screen lies behind this one, unless a shortcut opened it)
        startActivity(
            Intent(this, MainActivity::class.java)
                .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP)
                .putExtra(HomeMenu.EXTRA_PAGE, page.name)
                .putExtra("titleId", game?.titleId ?: 0L)
                .putExtra("gameTitle", game?.title ?: "")
        )
        finish()
    }

    /**
     * Claudhar: back from the settings the 3DS HOME Menu opened. The menu starts anew: woken, it
     * restarts the console itself, which takes twice as long. Beside a paused game it is woken all
     * the same, as the game would be lost. UI thread.
     */
    private fun onHomeMenuPageLeft() {
        if (HomeMenu.openPage != null && HomeMenu.beside == HomeMenu.Beside.GAME_PAUSED) {
            HomeMenu.openPage = null
            NativeLibrary.homeMenuPageClosed()
            return
        }
        if (HomeMenu.openPage != null && !startHomeMenu()) {
            HomeMenu.openPage = null
            NativeLibrary.homeMenuPageClosed()
        }
    }

    /**
     * Claudhar: the 3DS HOME Menu's Notifications look for a newer Claudhar, as Check For Updates
     * does; the menu is woken when nothing is found or the dialog is closed. Either way the user
     * has looked, and the dot goes.
     */
    private fun checkForUpdates() {
        lifecycleScope.launch {
            val found = try {
                UpdateChecker.check(applicationContext) != null
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                showToast(
                    getString(R.string.update_check_failed, e.message ?: e.javaClass.simpleName)
                )
                NativeLibrary.homeMenuPageClosed()
                return@launch
            }
            UpdateDot.looked(applicationContext)
            if (!found || supportFragmentManager.isStateSaved) {
                if (!found) {
                    showToast(
                        getString(
                            R.string.update_none,
                            getString(R.string.app_name),
                            UpdateChecker.installedVersion
                        )
                    )
                }
                NativeLibrary.homeMenuPageClosed()
                return@launch
            }
            supportFragmentManager.registerFragmentLifecycleCallbacks(
                object : FragmentManager.FragmentLifecycleCallbacks() {
                    override fun onFragmentDestroyed(manager: FragmentManager, closed: Fragment) {
                        if (closed is UpdateDialogFragment) {
                            manager.unregisterFragmentLifecycleCallbacks(this)
                            NativeLibrary.homeMenuPageClosed()
                        }
                    }
                },
                false
            )
            UpdateDialogFragment.showIfNotShown(supportFragmentManager)
        }
    }

    // Claudhar: for checkForUpdates
    private fun showToast(text: String) =
        Toast.makeText(applicationContext, text, Toast.LENGTH_LONG).show()

    override fun onStop() {
        secondaryDisplayManager.releasePresentation()
        super.onStop()
    }

    override fun onPause() {
        gamepadEventHandler.reset()
        super.onPause()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        enableFullscreenImmersive()
        super.onWindowFocusChanged(hasFocus)
    }

    public override fun onRestart() {
        super.onRestart()
        secondaryDisplayManager.updateDisplay()
        NativeLibrary.reloadCameraDevices()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putBoolean("isEmulationRunning", isEmulationRunning)
        outState.putBoolean("isEmulationReady", isEmulationReady)
        outState.putBoolean("isRotationBlocked", isRotationBlocked)
    }

    override fun onRestoreInstanceState(savedInstanceState: Bundle) {
        super.onRestoreInstanceState(savedInstanceState)
        isEmulationRunning = savedInstanceState.getBoolean("isEmulationRunning", false)
        isEmulationReady = savedInstanceState.getBoolean("isEmulationReady", false)
        isRotationBlocked = savedInstanceState.getBoolean("isRotationBlocked", isRotationBlocked)
    }

    override fun onDestroy() {
        EmulationLifecycleUtil.removeHook(onShutdown)
        NativeLibrary.playTimeManagerStop()
        isEmulationRunning = false
        instance = null
        ScreenBrightness.dropOverride(this) // Claudhar
        secondaryDisplayManager.releasePresentation()
        secondaryDisplayManager.releaseVD()

        if (isFinishing) {
            CitraSettings.activeSettings.changeToGlobalContext()
            processGame = null
            NativeLibrary.stopEmulation()
        }

        super.onDestroy()
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<String>,
        grantResults: IntArray
    ) {
        when (requestCode) {
            NativeLibrary.REQUEST_CODE_NATIVE_CAMERA -> {
                if (grantResults[0] != PackageManager.PERMISSION_GRANTED &&
                    shouldShowRequestPermissionRationale(permission.CAMERA)
                ) {
                    MessageDialogFragment.newInstance(
                        R.string.camera,
                        R.string.camera_permission_needed
                    ).show(supportFragmentManager, MessageDialogFragment.TAG)
                }
                NativeLibrary.cameraPermissionResult(
                    grantResults[0] == PackageManager.PERMISSION_GRANTED
                )
            }

            NativeLibrary.REQUEST_CODE_NATIVE_MIC -> {
                if (grantResults[0] != PackageManager.PERMISSION_GRANTED &&
                    shouldShowRequestPermissionRationale(permission.RECORD_AUDIO)
                ) {
                    MessageDialogFragment.newInstance(
                        R.string.microphone,
                        R.string.microphone_permission_needed
                    ).show(supportFragmentManager, MessageDialogFragment.TAG)
                }
                NativeLibrary.micPermissionResult(
                    grantResults[0] == PackageManager.PERMISSION_GRANTED
                )
            }

            else -> super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        }
    }

    fun onEmulationStarted() {
        emulationViewModel.setEmulationStarted(true)
        isEmulationReady = true
        if (isRotationBlocked) {
            isRotationBlocked = false
            applyOrientationSettings()
        }
        Toast.makeText(
            applicationContext,
            getString(R.string.emulation_menu_help),
            Toast.LENGTH_LONG
        ).show()
    }

    fun displayMultiplayerDialog() {
        val dialog = NetPlayDialog(this)
        dialog.show()
    }

    fun addNetPlayMessages(type: Int, msg: String) {
        NetPlayManager.addNetPlayMessage(type, msg)
    }

    private fun enableFullscreenImmersive() {
        val attributes = window.attributes

        attributes.layoutInDisplayCutoutMode =
            if (CitraSettings.activeSettings.get(BooleanSetting.EXPAND_TO_CUTOUT_AREA)) {
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
            } else {
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER
            }

        window.attributes = attributes

        WindowCompat.setDecorFitsSystemWindows(window, false)

        WindowInsetsControllerCompat(window, window.decorView).let { controller ->
            controller.hide(WindowInsetsCompat.Type.systemBars())
            controller.systemBarsBehavior =
                WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        }
    }

    fun applyOrientationSettings() {
        requestedOrientation = CitraSettings.activeSettings.get(IntSetting.ORIENTATION_OPTION)
    }

    // Gets button presses
    @Suppress("DEPRECATION")
    @SuppressLint("GestureBackNavigation")
    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        // TODO: Move this check into native code - prevents crash if input pressed before starting emulation
        if (!NativeLibrary.isRunning()) {
            // Claudhar: Back gives up the loading from a 3DS, as the Cancel button does
            return event.keyCode == KeyEvent.KEYCODE_BACK &&
                event.action == KeyEvent.ACTION_UP &&
                ArticLoad.state.value?.isCancellable == true && emulationFragment.cancelArticLoad()
        }

        if (emulationFragment.isDrawerOpen()) {
            return super.dispatchKeyEvent(event)
        }

        when (event.action) {
            KeyEvent.ACTION_DOWN -> {
                // On some devices, the back gesture / button press is not intercepted by androidx
                // and fails to open the emulation menu. So we're stuck running deprecated code to
                // cover for either a fault on androidx's side or in OEM skins (MIUI at least)

                if (event.keyCode == KeyEvent.KEYCODE_BACK) {
                    // If the hotkey is pressed, we don't want to open the drawer
                    if (!gamepadEventHandler.hotkeyIsPressed) {
                        onBackPressed()
                        return true
                    }
                }
                return gamepadEventHandler.handleKeyPress(event)
            }

            KeyEvent.ACTION_UP -> {
                return gamepadEventHandler.handleKeyRelease(event)
            }

            else -> {
                return false
            }
        }
    }

    private fun onAmiiboSelected(selectedFile: String) {
        val success = NativeLibrary.loadAmiibo(selectedFile)
        if (!success) {
            Log.error("[EmulationActivity] Failed to load Amiibo file: $selectedFile")
            MessageDialogFragment.newInstance(
                R.string.amiibo_load_error,
                R.string.amiibo_load_error_message
            ).show(supportFragmentManager, MessageDialogFragment.TAG)
        }
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        // TODO: Move this check into native code - prevents crash if input pressed before starting emulation
        if (!NativeLibrary.isRunning() ||
            (event.source and InputDevice.SOURCE_CLASS_JOYSTICK == 0) ||
            emulationFragment.isDrawerOpen()
        ) {
            return super.dispatchGenericMotionEvent(event)
        }

        return gamepadEventHandler.handleMotionEvent(event)
    }

    fun showAnime4kDialog() {
        MaterialAlertDialogBuilder(this)
            .setTitle(R.string.incompatible_texture_filter)
            .setMessage(R.string.incompatible_texture_filter_description)
            .setPositiveButton(android.R.string.ok, null)
            .setCancelable(false)
            .show()
    }

    val openAmiiboFileLauncher =
        registerForActivityResult(OpenFileResultContract()) { result: Intent? ->
            if (result == null) return@registerForActivityResult
            val selectedFiles = FileBrowserHelper.getSelectedFiles(
                result,
                applicationContext,
                listOf<String>("bin")
            ) ?: return@registerForActivityResult
            if (BuildUtil.isGooglePlayBuild) {
                onAmiiboSelected(selectedFiles[0])
            } else {
                val fileUri = selectedFiles[0].toUri()
                val nativePath = "!" + NativeLibrary.getNativePath(fileUri)
                onAmiiboSelected(nativePath)
            }
        }

    val openImageLauncher =
        registerForActivityResult(ActivityResultContracts.PickVisualMedia()) { result: Uri? ->
            // (Also where the picker was left without a picture: the emulation thread waits for
            // the answer, StillImageCameraHelper.openFilePicker)
            onFilePickerResult(result?.toString())
        }

    companion object {
        private var instance: EmulationActivity? = null
        var processGame: Game? = null
        fun isRunning(): Boolean = instance?.isEmulationRunning ?: false

        private const val FASTEST_HZ = 10000f

        // Claudhar: how long a press of HOME may take, with saving the state and pausing the game
        private const val HOME_AGAIN_MS = 6000L

        // Long enough for the menu, at 60 frames a second or fewer, to see the button held
        private const val B_PRESS_MS = 100L

        // Claudhar: turbo went on or off (TurboHelper, on any thread): the display's rate follows
        fun onTurboChanged() {
            instance?.let { activity -> activity.runOnUiThread { activity.applyRefreshRate() } }
        }
    }
}
