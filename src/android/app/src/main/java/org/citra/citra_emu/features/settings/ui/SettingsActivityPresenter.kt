// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

package org.citra.citra_emu.features.settings.ui

import android.net.Uri
import android.os.Bundle
import androidx.documentfile.provider.DocumentFile
import org.citra.citra_emu.CitraApplication
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.features.settings.model.AbstractSetting
import org.citra.citra_emu.features.settings.model.BooleanSetting
import org.citra.citra_emu.features.settings.model.CitraSettings
import org.citra.citra_emu.features.settings.model.IntSetting
import org.citra.citra_emu.features.settings.model.SettingsViewModel
import org.citra.citra_emu.features.settings.model.StringSetting
import org.citra.citra_emu.features.settings.utils.SettingsFile
import org.citra.citra_emu.utils.BundledMods
import org.citra.citra_emu.utils.DirectoryInitialization
import org.citra.citra_emu.utils.FileUtil
import org.citra.citra_emu.utils.HomeMenu
import org.citra.citra_emu.utils.Log
import org.citra.citra_emu.utils.PermissionsHandler
import org.citra.citra_emu.utils.SystemSaveGame
import org.citra.citra_emu.utils.TurboHelper

class SettingsActivityPresenter(
    private val activityView: SettingsActivityView,
    private val viewModel: SettingsViewModel
) {
    val editingSettings: CitraSettings get() = viewModel.editingSettings

    private var shouldSave = false
    private lateinit var menuTag: String
    private lateinit var gameId: String
    private lateinit var gameTitle: String

    fun onCreate(savedInstanceState: Bundle?, menuTag: String, gameId: String, gameTitle: String) {
        this.menuTag = menuTag
        this.gameId = gameId
        this.gameTitle = gameTitle

        // Claudhar: a page kept over a turn of the screen reads this before onResume
        if (DirectoryInitialization.areCitraDirectoriesReady()) {
            SystemSaveGame.load()
        }

        if (savedInstanceState != null) {
            shouldSave = savedInstanceState.getBoolean(KEY_SHOULD_SAVE)
        } else {
            // sync the active settings into my local settings appropriately
            // if we are editing global settings rom a game, this should just work
            // to sync only the global settings into the local version
            editingSettings.gameId = if (gameId != "") gameId else null
            editingSettings.mergeSettings(CitraSettings.activeSettings)

            // if we are editing per-game settings when the game is not loaded,
            // we need to load the per-game settings now from the ini file
            if (gameId != "" && CitraSettings.activeSettings.gameId != gameId) {
                SettingsFile.loadCustomSettings(editingSettings, gameId)
            }
        }
    }

    fun onResume() {
        SystemSaveGame.load()
    }

    // Claudhar: saves the settings already here when the user leaves: the screen below resumes
    // before onStop, and the 3DS HOME Menu there starts anew with them
    fun onPause(finishing: Boolean) {
        SystemSaveGame.save()
        onStop(finishing)
    }

    fun onStart() {
        prepareDirectoriesIfNeeded()
    }

    private fun loadSettingsUI() {
        // Claudhar: Quick Settings and System show the console's profile, and as the first page
        // they are built before onResume loaded it, which crashed
        SystemSaveGame.load()
        activityView.showSettingsFragment(menuTag, false, gameId, gameTitle)
        activityView.onSettingsFileLoaded()
    }

    private fun prepareDirectoriesIfNeeded() {
        if (!DirectoryInitialization.areCitraDirectoriesReady()) {
            DirectoryInitialization.start()
        }
        loadSettingsUI()
    }

    private fun updateAndroidImageVisibility() {
        val dataDirTreeUri: Uri
        val dataDirDocument: DocumentFile
        val nomediaFileDocument: DocumentFile?
        val nomediaFileExists: Boolean
        try {
            dataDirTreeUri = PermissionsHandler.citraDirectory
            dataDirDocument =
                DocumentFile.fromTreeUri(CitraApplication.appContext, dataDirTreeUri)!!
            nomediaFileDocument = dataDirDocument.findFile(".nomedia")
            nomediaFileExists = (nomediaFileDocument != null)
        } catch (e: Exception) {
            Log.error(
                "[SettingsActivity]: Error occurred while trying to find .nomedia, error: " +
                    e.message
            )
            return
        }

        if (editingSettings.get(BooleanSetting.ANDROID_HIDE_IMAGES)) {
            if (!nomediaFileExists) {
                Log.info("[SettingsActivity]: Attempting to create .nomedia in user data directory")
                FileUtil.createFile(dataDirTreeUri.toString(), ".nomedia")
            }
        } else if (nomediaFileExists) {
            Log.info("[SettingsActivity]: Attempting to delete .nomedia in user data directory")
            nomediaFileDocument!!.delete()
        }
    }

    fun onStop(finishing: Boolean) {
        if (finishing && shouldSave) {
            Log.debug("[SettingsActivity] Settings activity stopping. Saving settings to INI...")
            shouldSave = false // Claudhar: onPause saves, so that onStop does not do it again
            if (editingSettings.isPerApp()) {
                BundledMods.syncWideMod(CitraApplication.appContext, editingSettings)
                SettingsFile.saveCustomFile(editingSettings, activityView)
            } else {
                SettingsFile.saveGlobalFile(editingSettings, activityView)
            }
            if (changesWaitForStart()) {
                HomeMenu.noteNextStart(editingSettings.gameId)
            }
            // merge the edited settings back into the active settings
            CitraSettings.activeSettings.mergeSettings(editingSettings)
            NativeLibrary.reloadSettings()
            applyChangedSettings()
        }
    }

    /**
     * Claudhar: whether a setting was changed here that a running game does not take. Compared
     * with the active settings, so before they are replaced. UI thread.
     */
    private fun changesWaitForStart(): Boolean {
        val active = CitraSettings.activeSettings
        val settings = listOf<List<AbstractSetting<*>>>(
            BooleanSetting.entries,
            IntSetting.entries,
            StringSetting.entries
        ).flatten()
        return settings.any {
            when {
                it.isRuntimeEditable -> false

                editingSettings.isPerApp() -> editingSettings.get(it) != active.get(it)

                // (A value of the game's own hides the general one)
                else -> !active.hasOverride(it) &&
                    editingSettings.getGlobalOrDefault(it) != active.getGlobalOrDefault(it)
            }
        }
    }

    fun onSettingChanged() {
        shouldSave = true
    }

    fun onSettingsReset() {
        shouldSave = false
    }

    fun applyChangedSettings() {
        NativeLibrary.updateFramebuffer(NativeLibrary.isPortraitMode())
        updateAndroidImageVisibility()
        TurboHelper.reloadTurbo(false) // TODO: Can this go somewhere else? -OS
    }

    fun saveState(outState: Bundle) {
        outState.putBoolean(KEY_SHOULD_SAVE, shouldSave)
    }

    companion object {
        private const val KEY_SHOULD_SAVE = "should_save"
    }
}
