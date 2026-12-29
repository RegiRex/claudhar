// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.content.Context
import android.content.Intent
import android.net.Uri
import androidx.preference.PreferenceManager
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
        ADD_GAMES(8),

        /** Not a page: the brightness was set, to the level given in the title ID's place */
        BRIGHTNESS(9);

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

    private const val REGIONS = 7
    private const val PREF_FILES_NOTICE = "ClaudharHomeMenuFilesNotice"

    // The kinds of title the menu lists as games: applications and demos
    private const val TITLE_HIGH_APPLICATION = 0x00040000L
    private const val TITLE_HIGH_DEMO = 0x00040002L

    /** The settings page opened over the menu, over a turn of the screen too. UI thread. */
    var openPage: Page? = null

    /** Games may have been added: the next start of the menu looks through the folders first */
    @Volatile
    var scanFirst = false

    /** The menu's file, of the region set in the settings or else the first there is, or null. */
    private fun menuPath(): String? {
        val set = CitraSettings.activeSettings.getGlobalOrDefault(IntSetting.EMULATED_REGION)
        return (listOf(set) + (0 until REGIONS))
            .filter { it in 0 until REGIONS }
            .map { NativeLibrary.getHomeMenuPath(it) }
            .firstOrNull { it.isNotEmpty() }
    }

    /**
     * The menu as a program to start, with its title ID, so that its Per-Application Settings and
     * GPU driver apply. Null without its system files. [path] is the file of a region chosen by
     * the user.
     */
    fun game(path: String? = menuPath()): Game? {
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
            title = CitraApplication.appContext.getString(R.string.home_menu),
            path = path,
            titleId = file.titleId,
            mediaType = Game.MediaType.NAND,
            filename = ""
        )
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
        isRunning = isMenu(path)
        if (!isRunning) {
            NativeLibrary.homeMenuStop()
            return
        }
        if (scanFirst) {
            scanFirst = false
            GameHelper.getGames()
        }
        val games = library().filter {
            val high = it.titleId ushr 32
            it.valid && !it.isInstalled &&
                (high == TITLE_HIGH_APPLICATION || high == TITLE_HIGH_DEMO)
        }.distinctBy { it.titleId }
        NativeLibrary.homeMenuStart(
            games.map { it.titleId }.toLongArray(),
            games.map { it.path }.toTypedArray()
        )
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
