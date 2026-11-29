// Copyright 2025-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026: Azahar's per-application settings ported onto 2126.2;
// later changes are marked "Claudhar:".

package org.citra.citra_emu.utils

import android.widget.Toast
import org.citra.citra_emu.CitraApplication
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R
import org.citra.citra_emu.features.settings.model.CitraSettings
import org.citra.citra_emu.features.settings.model.IntSetting

object TurboHelper {
    private var turboSpeedEnabled = false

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

        if (showToast) {
            Toast.makeText(context, toastMessage, Toast.LENGTH_SHORT).show()
        }
    }

    // Claudhar: each change is logged, since the owner toggles turbo to mark a battle or a
    // race and the 10-second log lines cannot show the moment. Since 0.0.10-alpha the
    // renderer is also asked for a "Claudhar mark:" line, which holds its draw counters as
    // they stand at the game's next frame, so that what was drawn between two marks, and
    // with which shaders, can be read. The native side ignores the request while no game
    // runs (a game start turns turbo off).
    fun setTurboEnabled(state: Boolean, showToast: Boolean) {
        if (state != turboSpeedEnabled) {
            Log.info("[Turbo] turbo " + if (state) "on" else "off")
            NativeLibrary.requestLedgerMark()
        }
        turboSpeedEnabled = state
        reloadTurbo(showToast)
    }

    fun toggleTurbo(showToast: Boolean) {
        setTurboEnabled(!TurboHelper.isTurboSpeedEnabled(), showToast)
    }
}
