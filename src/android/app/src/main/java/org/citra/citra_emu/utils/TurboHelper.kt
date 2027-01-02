// Copyright 2025-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

package org.citra.citra_emu.utils

import android.widget.Toast
import org.citra.citra_emu.CitraApplication
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R
import org.citra.citra_emu.activities.EmulationActivity
import org.citra.citra_emu.features.settings.model.CitraSettings
import org.citra.citra_emu.features.settings.model.IntSetting

object TurboHelper {
    private var turboSpeedEnabled = false

    /** Claudhar: turbo is on only while its Hold button is down. UI thread. */
    private var isHeld = false

    /** Claudhar: whether the game paused behind the 3DS HOME Menu had turbo on. UI thread. */
    private var gameHadTurbo = false

    fun isTurboSpeedEnabled(): Boolean = turboSpeedEnabled

    fun reloadTurbo(showToast: Boolean) {
        val context = CitraApplication.appContext
        val toastMessage: String

        if (turboSpeedEnabled) {
            NativeLibrary.setTemporaryFrameLimit(
                CitraSettings.activeSettings.get(IntSetting.TURBO_LIMIT).toDouble()
            )
            toastMessage = context.getString(R.string.turbo_enabled_toast)
        } else {
            NativeLibrary.disableTemporaryFrameLimit()
            toastMessage = context.getString(R.string.turbo_disabled_toast)
        }
        // Claudhar: Fastest Refresh Rate in Turbo
        EmulationActivity.onTurboChanged()

        if (showToast) {
            Toast.makeText(context, toastMessage, Toast.LENGTH_SHORT).show()
        }
    }

    fun setTurboEnabled(state: Boolean, showToast: Boolean) {
        isHeld = false // Claudhar
        turboSpeedEnabled = state
        reloadTurbo(showToast)
    }

    /**
     * Claudhar: the Turbo Hold button went down or up. Letting go ends only the turbo it began:
     * not that of a game resumed while the button was down. UI thread.
     */
    fun holdTurbo(pressed: Boolean) {
        if (pressed || isHeld) {
            setTurboEnabled(pressed, false)
            isHeld = pressed
        }
    }

    /**
     * Claudhar: the 3DS HOME Menu opened over a game. The menu runs at its own speed, and the
     * game's turbo is kept for [onGameResumed]; one that was only held is not. UI thread.
     */
    fun onGamePaused() {
        gameHadTurbo = turboSpeedEnabled && !isHeld
        setTurboEnabled(false, false)
    }

    /** Claudhar: back in that game, with turbo as it was left, at the game's limit. UI thread. */
    fun onGameResumed() {
        setTurboEnabled(gameHadTurbo, false)
    }

    fun toggleTurbo(showToast: Boolean) {
        setTurboEnabled(!TurboHelper.isTurboSpeedEnabled(), showToast)
    }
}
