// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.content.Context
import androidx.preference.PreferenceManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import java.text.DateFormat
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R
import org.citra.citra_emu.model.Game

/**
 * The state Claudhar saves by itself when HOME is pressed in a game that was started from the 3DS
 * HOME Menu. It has a slot of its own (HOME_STATE_SLOT in native.cpp) that the save state menus do
 * not show, so it never takes the place of one the user saved. The next start of the game offers
 * to go on from it, until the user starts fresh. All of it runs on the UI thread.
 */
object HomeState {
    /** The native side's HOME_STATE_SLOT */
    private const val SLOT = 20

    private const val PREF_OFFER = "ClaudharHomeState_"

    /** HOME was pressed in the game with [titleId], and its state is being saved. */
    fun saved(context: Context, titleId: Long) {
        PreferenceManager.getDefaultSharedPreferences(context).edit()
            .putBoolean(key(titleId), true).apply()
    }

    /**
     * [game] is about to start from the beginning: asks first whether to go on from its state, if
     * there is one this build can load. [start] gets the slot to load, or [none] to start fresh;
     * [cancelled] is called when the question is dismissed.
     */
    fun ask(
        context: Context,
        game: Game,
        none: Int,
        cancelled: () -> Unit = {},
        start: (Int) -> Unit
    ) {
        val preferences = PreferenceManager.getDefaultSharedPreferences(context)
        val state = if (game.titleId != 0L && preferences.getBoolean(key(game.titleId), false)) {
            NativeLibrary.getHomeStateInfo(game.titleId)?.firstOrNull()
        } else {
            null
        }
        val time = state?.time
        if (time == null) {
            start(none)
            return
        }
        val saved = DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(time)
        MaterialAlertDialogBuilder(context)
            .setTitle(R.string.claudhar_home_state_title)
            .setMessage(context.getString(R.string.claudhar_home_state_message, game.title, saved))
            .setPositiveButton(R.string.claudhar_home_state_resume) { _, _ -> start(SLOT) }
            .setNegativeButton(R.string.claudhar_home_state_fresh) { _, _ ->
                preferences.edit().remove(key(game.titleId)).apply()
                start(none)
            }
            .setOnCancelListener { cancelled() }
            .show()
    }

    private fun key(titleId: Long) = PREF_OFFER + String.format("%016X", titleId)
}
