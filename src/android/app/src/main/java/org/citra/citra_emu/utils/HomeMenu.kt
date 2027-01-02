// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.lifecycle.lifecycleScope
import androidx.preference.PreferenceManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.citra.citra_emu.CitraApplication
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R
import org.citra.citra_emu.activities.EmulationActivity
import org.citra.citra_emu.features.settings.model.BooleanSetting
import org.citra.citra_emu.features.settings.model.CitraSettings
import org.citra.citra_emu.features.settings.model.IntSetting
import org.citra.citra_emu.model.Game

/**
 * The 3DS HOME Menu as Claudhar's main menu: finds the menu among the system files, gives it the
 * library's games before it runs, and finds the game it asks for. EmulationActivity opens what the
 * menu opens; the core's side is src/claudhar/home_menu.
 */
object HomeMenu {
    /** What the menu opens. The values are those of Claudhar::HomeMenu::Page. */
    enum class Page(val value: Int) {
        GAME(1),
        SETTINGS(2),
        QUICK_SETTINGS(3),
        MULTIPLAYER(4),
        UPDATES(5),
        GPU_DRIVERS(6),
        GAME_LIST(7),

        /** Not a page: the brightness was set, to the level given in the title ID's place */
        BRIGHTNESS(9),

        /** Not a page: the menu has started and is on screen */
        READY(10),

        /** The pop-up menu of the game with the title ID, over the menu */
        GAME_OPTIONS(11),

        // Not pages: what became of a press of HOME in a game, see Claudhar::HomeMenu::Page
        GAME_PAUSED(12),
        GAME_RESUMED(13),
        GAME_KEPT(14),
        GAME_CLOSED(15),
        MENU_FAILED(16),

        /** Not a page: the menu saved a screenshot, at the path given */
        PICTURE(17),

        /** Not a page: the program restarts the console, which leads back to the menu */
        CONSOLE_RESET(18),

        /** Miiverse lacks Nimbus's patch: what it needs is told over the menu */
        MIIVERSE_SETUP(19),

        /** Miiverse waits while the user is told what is in the way of Pretendo Network */
        MIIVERSE_CHECK(20);

        companion object {
            fun fromInt(value: Int): Page? = entries.find { it.value == value }
        }
    }

    /** On EmulationActivity's intent: the game was started in the HOME Menu, so it returns there */
    const val EXTRA_FROM_MENU = "claudharFromHomeMenu"

    /** On EmulationActivity's intent: starts the menu anew even if it is what runs */
    const val EXTRA_RESTART = "claudharRestartHomeMenu"

    /** On MainActivity's intent: the name of the menu's page to show, which ends the menu */
    const val EXTRA_PAGE = "claudharHomeMenuPage"

    /**
     * Closes the pop-up menu of a game that lies over the menu's Save-Data Backup page, while it
     * does. For a tap on the page's own Back button. UI thread.
     */
    var closeGameOptions: (() -> Unit)? = null

    /** The part of the bottom display, from its lower edge, in which the menu's Back button is */
    const val BACK_BUTTON_SHARE = 0.28f

    private const val REGIONS = 7

    // isMainMenu's wait for the app's folders and settings
    private const val FOLDERS_TIMEOUT_MS = 10_000L
    private const val FOLDERS_CHECK_MS = 20L

    // The path of the cartridge in the emulated slot, Azahar's own, and of the last one that
    // Claudhar put there itself
    private const val PREF_CARTRIDGE = "insertedCartridge"
    const val PREF_AUTO_CARTRIDGE = "ClaudharAutoCartridge"

    private const val PREF_DEFAULT_APPS = "ClaudharDefaultAppsFolder_"
    private const val FOLDER_NOT_YET = 1

    // The menu's system save is 0002xxxx, after the middle of its title ID
    private const val SAVE_ID = 0x00020000
    private const val TITLE_HIGH_SYSTEM = 0x00040010L shl 32
    private const val TITLE_HIGH_APPLET = 0x00040030L shl 32
    private val MENU_TITLE = Regex("/00040030/([0-9a-fA-F]{8})/")

    // The menu's title ID in each region, with the first ID of the region's applications
    private val MENU_REGIONS = mapOf(
        0x00008202 to 0x20000L, // Japan
        0x00008F02 to 0x21000L, // Americas
        0x00009802 to 0x22000L, // Europe and Australia
        0x0000A102 to 0x26000L, // China
        0x0000A902 to 0x27000L, // Korea
        0x0000B102 to 0x28000L // Taiwan
    )

    // The folder's applications in its order, by their place in a region: Nintendo 3DS Camera and
    // Sound, AR Games, Face Raiders, Download Play, Nintendo Zone, Health and Safety Information,
    // eShop; last the old 3DS's versions of two, which would leave a gap where they are hidden
    private val DEFAULT_APPS = longArrayOf(
        0x400, 0x500, 0xE00, 0x20000D00, 0x100, 0xB00, 0x20000300, 0x900, 0xD00, 0x300
    )
    private const val PREF_FILES_NOTICE = "ClaudharHomeMenuFilesNotice"

    private const val NIMBUS = 0x000400000D40D200L

    // Of Claudhar::HomeMenu::NimbusState
    private const val NIMBUS_FINISHED = 0
    private const val NIMBUS_HALF_DONE = 2

    // The kinds of title the menu lists as games: applications and demos
    private const val TITLE_HIGH_APPLICATION = 0x00040000L
    private const val TITLE_HIGH_DEMO = 0x00040002L

    /** Whether the menu is open beside a game started from it. */
    enum class Beside {
        /** It is not: the game is in use, or the menu runs alone */
        NO,

        /** The game is paused behind it */
        GAME_PAUSED,

        /** The game has ended, and the menu goes on in its place */
        GAME_CLOSED
    }

    /** See [Beside]. Set on the UI thread, and by [prepareRun] before the core runs. */
    @Volatile
    var beside = Beside.NO
        private set

    /** The program that starts was started from the menu. Set on the UI thread before it runs. */
    @Volatile
    var startsFromMenu = false

    /** The menu came to the front beside the game, or left it again. UI thread. */
    fun changeBeside(now: Beside) {
        beside = now
        isRunning = now != Beside.NO
    }

    /**
     * Tells the user that what was changed in the settings counts from the next start of the game
     * paused behind the menu. Silent without such a game, and for the settings of another game
     * ([gameId]; null for the general ones). UI thread.
     */
    fun noteNextStart(gameId: String?) {
        if (beside != Beside.GAME_PAUSED ||
            (!gameId.isNullOrEmpty() && gameId != CitraSettings.activeSettings.gameId)
        ) {
            return
        }
        Toast.makeText(
            CitraApplication.appContext,
            R.string.claudhar_home_menu_next_start,
            Toast.LENGTH_LONG
        ).show()
    }

    /** The settings page opened over the menu, over a turn of the screen too. UI thread. */
    var openPage: Page? = null

    /** Games may have been added: the next start of the menu looks through the folders first */
    @Volatile
    var scanFirst = false

    /** The file of the region set in the settings or else the first there is, or null. */
    private fun systemPath(ofRegion: (Int) -> String): String? {
        val set = CitraSettings.activeSettings.getGlobalOrDefault(IntSetting.EMULATED_REGION)
        return (listOf(set) + (0 until REGIONS))
            .filter { it in 0 until REGIONS }
            .map(ofRegion)
            .firstOrNull { it.isNotEmpty() }
    }

    /** The menu's file, see [systemPath]. */
    private fun menuPath(): String? = systemPath { NativeLibrary.getHomeMenuPath(it) }

    /**
     * The menu as a program to start, with its title ID, so that its Per-Application Settings and
     * GPU driver apply. Null without its system files. [path] is the file of a region chosen by
     * the user.
     */
    fun game(path: String? = menuPath()): Game? =
        systemProgram(path, CitraApplication.appContext.getString(R.string.home_menu))

    /**
     * Whether the user folder has all that the Artic Setup Tool brings from a 3DS, by its setup for
     * the old and for the new 3DS. Looks at many files where some are there. IO thread.
     */
    fun areFilesComplete(): Boolean =
        DirectoryInitialization.areCitraDirectoriesReady() && menuPath() != null &&
            NativeLibrary.isFullConsoleLinked() &&
            NativeLibrary.areSystemTitlesInstalled().all { it }

    /** A program of the console's own at [path] to start, shown as [title]. Null without it. */
    private fun systemProgram(path: String?, title: String): Game? {
        if (path.isNullOrEmpty()) {
            return null
        }
        val file = GameHelper.getGame(
            Uri.parse(path),
            isInstalled = false,
            addedToLibrary = false,
            mediaType = Game.MediaType.NAND,
            knownFilename = ""
        )
        return Game(
            valid = true,
            title = title,
            path = path,
            titleId = file.titleId,
            mediaType = Game.MediaType.NAND,
            filename = ""
        )
    }

    /**
     * Whether the app opens into the menu: it is on and has its system files. Waits for the app's
     * folders and settings, which another thread may still be reading. UI thread.
     */
    suspend fun isMainMenu(): Boolean {
        withTimeoutOrNull(FOLDERS_TIMEOUT_MS) {
            while (!DirectoryInitialization.areCitraDirectoriesReady() ||
                CitraSettings.activeSettings.getAllGlobal().isEmpty()
            ) {
                delay(FOLDERS_CHECK_MS)
            }
        } ?: return false
        return CitraSettings.activeSettings.getGlobalOrDefault(BooleanSetting.HOME_MENU) &&
            game() != null
    }

    /** Whether [path] is the 3DS's own System Settings, see [openConsoleSettings]. */
    fun isConsoleSettings(path: String): Boolean =
        (0 until REGIONS).any { NativeLibrary.getSystemSettingsPath(it) == path }

    /**
     * Opens the page where a Nintendo Network ID is linked ([openConsoleSettings]) once Nimbus has
     * moved the console to Pretendo in full, as an account made before that fails to link. What
     * is missing is told first, with a way to Nimbus, as are settings Pretendo does not work with;
     * the user may still go on. UI thread.
     */
    fun openAccountSettings(activity: AppCompatActivity) {
        if (isGameInTheWay()) {
            openConsoleSettings(activity) // Says so
            return
        }
        activity.lifecycleScope.launch {
            val (nimbus, state) = withContext(Dispatchers.IO) {
                val path = NativeLibrary.getNimbusPath(NIMBUS)
                val game = if (path.isEmpty()) null else findGame(NIMBUS, path)
                Pair(game, NativeLibrary.getNimbusState())
            }
            if (state == NIMBUS_FINISHED) {
                // (Settings that are changed count for the program that starts now)
                val open = {
                    Pretendo.askForAccount(activity) { openConsoleSettings(activity) }
                }
                Pretendo.checkSettings(activity, goOn = open, changed = open)
                return@launch
            }
            val message = when {
                nimbus == null -> R.string.claudhar_nimbus_missing
                state == NIMBUS_HALF_DONE -> R.string.claudhar_nimbus_half_done
                else -> R.string.claudhar_nimbus_not_switched
            }
            val dialog = MaterialAlertDialogBuilder(activity)
                .setTitle(R.string.claudhar_nimbus_first)
                .setMessage(message)
                .setNegativeButton(android.R.string.cancel, null)
                .setNeutralButton(R.string.claudhar_nimbus_anyway) { _, _ ->
                    openConsoleSettings(activity)
                }
            if (nimbus == null) {
                dialog.setPositiveButton(R.string.claudhar_miiverse_install) { _, _ ->
                    // (Asks again once it is there, now with the way to open it)
                    Homebrew.choose(activity) { openAccountSettings(activity) }
                }
            } else {
                dialog.setPositiveButton(R.string.claudhar_nimbus_open) { _, _ ->
                    startFromMenu(activity, nimbus)
                }
            }
            dialog.show()
        }
    }

    /** The title IDs of the programs on the way to Pretendo: Nimbus, the menu, System Settings. */
    fun pretendoPrograms(): List<Long> =
        listOf(NIMBUS) + MENU_REGIONS.flatMap { (menu, applications) ->
            listOf(TITLE_HIGH_APPLET or menu.toLong(), TITLE_HIGH_SYSTEM or applications)
        }

    /** Whether a game runs or is paused, which starting another program would end. UI thread. */
    private fun isGameInTheWay(): Boolean =
        beside == Beside.GAME_PAUSED || (NativeLibrary.isRunning() && !isRunning)

    /** Starts [program] in place of [activity] and the menu, to which it returns. UI thread. */
    private fun startFromMenu(activity: Activity, program: Game) {
        // The menu behind this page must not start anew for it (onHomeMenuPageLeft)
        openPage = null
        activity.startActivity(
            launchIntent(activity, program)
                .putExtra(EXTRA_FROM_MENU, true)
                .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP)
        )
        activity.finish()
    }

    /**
     * Starts the 3DS's own System Settings, which the menu's button for them does not: a Nintendo
     * Network ID, which Pretendo's take the place of, is linked there. They end in the menu.
     * [activity] is closed. Tells the user where a game is in the way or the program is
     * missing. UI thread.
     */
    fun openConsoleSettings(activity: Activity) {
        val inGame = isGameInTheWay()
        val program = systemProgram(
            systemPath { NativeLibrary.getSystemSettingsPath(it) },
            activity.getString(R.string.claudhar_console_settings)
        )
        if (inGame || program == null) {
            val message = if (inGame) {
                R.string.claudhar_console_settings_in_game
            } else {
                R.string.claudhar_console_settings_missing
            }
            Toast.makeText(activity, message, Toast.LENGTH_LONG).show()
            return
        }
        startFromMenu(activity, program)
    }

    /** Whether [path] is the menu of any region. */
    fun isMenu(path: String): Boolean =
        (0 until REGIONS).any { NativeLibrary.getHomeMenuPath(it) == path }

    /** An intent that runs [game] in EmulationActivity. */
    fun launchIntent(context: Context, game: Game): Intent =
        Intent(context, EmulationActivity::class.java).putExtra("game", game)

    /**
     * As the app opens: the menu to start, or null where it is off or has no
     * system files, which [filesMissing] then tells the user: the first time as true. UI thread.
     */
    fun gameAtStart(context: Context, filesMissing: (Boolean) -> Unit): Game? {
        if (!CitraSettings.activeSettings.getGlobalOrDefault(BooleanSetting.HOME_MENU)) {
            return null
        }
        game()?.let { return it }
        val preferences = PreferenceManager.getDefaultSharedPreferences(context)
        val first = !preferences.getBoolean(PREF_FILES_NOTICE, false)
        preferences.edit().putBoolean(PREF_FILES_NOTICE, true).apply()
        filesMissing(first)
        return null
    }

    /**
     * Before the core runs [path], on its thread: with the HOME Menu the library's games are told
     * to it, with anything else no menu is active. The games are those the list shows; right
     * after the app opens, those of its last scan, as a new one can take seconds.
     */
    fun prepareRun(path: String) {
        beside = Beside.NO
        isRunning = isMenu(path)
        Pretendo.prepareRun(isRunning || startsFromMenu)
        if (isConsoleSettings(path)) {
            NativeLibrary.sEmulationActivity.get()?.let { activity ->
                activity.runOnUiThread { Pretendo.watchSignIn(activity) }
            }
        }
        if (!isRunning) {
            // (The console's settings end by restarting it, which has to lead to the menu)
            val menu = if (startsFromMenu &&
                (
                    CitraSettings.activeSettings.getGlobalOrDefault(
                        BooleanSetting.HOME_MENU_PAUSE
                    ) || isConsoleSettings(path)
                    )
            ) {
                game()
            } else {
                null
            }
            if (menu == null) {
                NativeLibrary.homeMenuStop()
                return
            }
            val games = gamesForMenu()
            NativeLibrary.homeMenuPrepare(
                games.map { it.titleId }.toLongArray(),
                games.map { it.path }.toTypedArray(),
                menu.titleId
            )
            return
        }
        addDefaultApps(path)
        if (scanFirst) {
            scanFirst = false
            GameHelper.getGames()
        }
        val games = gamesForMenu()
        NativeLibrary.homeMenuStart(
            games.map { it.titleId }.toLongArray(),
            games.map { it.path }.toTypedArray()
        )
    }

    /** The library's games that the menu is shown as installed. */
    private fun gamesForMenu() = library().filter {
        val high = it.titleId ushr 32
        it.valid && !it.isInstalled &&
            (high == TITLE_HIGH_APPLICATION || high == TITLE_HIGH_DEMO)
    }.distinctBy { it.titleId }

    /**
     * Puts the console's own applications into a "Default Apps" folder, once: the user may rename
     * it, empty it or take it apart afterwards. It waits until the menu has saved a layout with
     * them in it, which is after its first run.
     */
    private fun addDefaultApps(path: String) {
        val preferences =
            PreferenceManager.getDefaultSharedPreferences(CitraApplication.appContext)
        val menu = MENU_TITLE.find(path)?.groupValues?.get(1)?.toInt(16) ?: return
        val key = PREF_DEFAULT_APPS + menu
        val region = MENU_REGIONS[menu] ?: return
        if (preferences.getBoolean(key, false)) {
            return
        }
        val titles = DEFAULT_APPS.map { TITLE_HIGH_SYSTEM or (region + it) }
        val result = NativeLibrary.homeMenuAddFolder(
            SAVE_ID or (menu ushr 8),
            CitraApplication.appContext.getString(R.string.claudhar_default_apps),
            titles.toLongArray()
        )
        Log.info("[HomeMenu] Default Apps folder: $result")
        if (result != FOLDER_NOT_YET) {
            preferences.edit().putBoolean(key, true).apply()
        }
    }

    /** The path of the cartridge in the emulated slot, empty without one. */
    fun cartridge(context: Context): String =
        PreferenceManager.getDefaultSharedPreferences(context).getString(PREF_CARTRIDGE, "") ?: ""

    /**
     * [game] starts: it goes into the emulated cartridge slot, where the menu shows it the next
     * time. A cartridge the user inserted stays until it is ejected, and a game that never was a
     * cartridge leaves the last one there.
     */
    fun insertLastPlayed(context: Context, game: Game) {
        if (!CitraSettings.activeSettings.getGlobalOrDefault(BooleanSetting.HOME_MENU) ||
            isMenu(game.path) || !game.isInsertable
        ) {
            return
        }
        val preferences = PreferenceManager.getDefaultSharedPreferences(context)
        val inserted = preferences.getString(PREF_CARTRIDGE, "")
        val ours = preferences.getString(PREF_AUTO_CARTRIDGE, "")
        if (inserted.isNullOrEmpty() || inserted == ours) {
            preferences.edit()
                .putString(PREF_CARTRIDGE, game.path)
                .putString(PREF_AUTO_CARTRIDGE, game.path)
                .apply()
        }
    }

    /**
     * Whether the menu is what runs or starts now, which then shows no shader messages. Set
     * by [prepareRun].
     */
    @Volatile
    var isRunning = false
        private set

    private fun library(): List<Game> = GameHelper.cachedGameList.toList()
        .ifEmpty { GameMetadataCache.loadInitialGames() }
        .ifEmpty { GameHelper.getGames() }

    /**
     * The library's entry for the title the menu starts from [path], or one made from that file,
     * such as an inserted cartridge's. Reads files. Null where it cannot be read.
     */
    fun findGame(titleId: Long, path: String): Game? {
        val games = library().filter { it.titleId == titleId }
        return games.firstOrNull { it.path == path }
            ?: games.firstOrNull { it.isInstalled }
            ?: games.firstOrNull()
            ?: path.takeIf { it.isNotEmpty() }?.let {
                GameHelper.getGame(
                    Uri.parse(it),
                    isInstalled = false,
                    addedToLibrary = false,
                    mediaType = Game.MediaType.GAME_CARD
                )
            }?.takeIf { it.valid }
    }
}
