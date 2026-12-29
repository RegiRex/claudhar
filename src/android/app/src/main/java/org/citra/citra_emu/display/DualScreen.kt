// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.display

import android.content.Context
import android.hardware.display.DisplayManager
import android.view.Display
import org.citra.citra_emu.CitraApplication
import org.citra.citra_emu.utils.Log

/**
 * Whether this device has two screens, such as the AYN Thor, the RG DDS and the Retroid Pocket
 * Duo: the 3DS HOME Menu is on by default there. Kept apart from the settings, which ask it while
 * they are being set up themselves.
 */
object DualScreen {
    /**
     * A second display that takes a presentation, as SecondaryDisplay looks for one, left aside
     * what is plugged in by HDMI. Looked up once, on the first thread that asks.
     */
    val isPresent: Boolean by lazy {
        val manager = CitraApplication.appContext
            .getSystemService(Context.DISPLAY_SERVICE) as DisplayManager
        val second = manager.displays.firstOrNull {
            it.displayId != Display.DEFAULT_DISPLAY &&
                (it.flags and Display.FLAG_PRESENTATION) != 0 &&
                (it.flags and Display.FLAG_PRIVATE) == 0 &&
                it.name != "HiddenDisplay" &&
                !it.name.contains("HDMI", ignoreCase = true)
        }
        Log.info("[DualScreen] Second screen: ${second?.name ?: "none"}")
        second != null
    }
}
