// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.display

import android.content.Intent
import android.database.ContentObserver
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.roundToInt
import org.citra.citra_emu.R
import org.citra.citra_emu.activities.EmulationActivity
import org.citra.citra_emu.utils.Log

/**
 * The 3DS HOME Menu's five brightness levels, as the device's own brightness: 20% to 100% of
 * Android's slider, on both screens. It is Android's setting that changes, and only when a level is
 * tapped, so the user's slider keeps working and has the last word. Android wants the user's
 * permission for it once. All of it runs on the UI thread.
 */
object ScreenBrightness {
    private const val LEVELS = 5
    private const val MAX = 255

    // The AYN Thor's setting for its two screens, in percent; other devices do not have it
    private const val DUAL_SCREEN_KEY = "dual_screen_brightness_level"

    // How long the device gets to carry the new brightness over to its second screen
    private const val SETTLE_MS = 500L

    private val handler = Handler(Looper.getMainLooper())

    // The level tapped before the permission was given
    private var waiting: Int? = null
    private var asked = false
    private var changedAt = 0L
    private var observer: ContentObserver? = null

    /** The menu's brightness was set to [level], 1 to 5. */
    fun set(activity: EmulationActivity, level: Int) {
        if (level !in 1..LEVELS || activity.isFinishing) {
            return
        }
        if (Settings.System.canWrite(activity)) {
            apply(activity, level)
        } else if (!asked) {
            ask(activity, level)
        }
    }

    /** The app is in front again: the permission may have been given for the level tapped. */
    fun onResume(activity: EmulationActivity) {
        val level = waiting ?: return
        waiting = null
        if (Settings.System.canWrite(activity)) {
            apply(activity, level)
        }
    }

    /** Asks once in a run of the app; after a no the levels do nothing, as before. */
    private fun ask(activity: EmulationActivity, level: Int) {
        asked = true
        MaterialAlertDialogBuilder(activity)
            .setTitle(R.string.claudhar_brightness)
            .setMessage(R.string.claudhar_brightness_permission)
            .setPositiveButton(android.R.string.ok) { _, _ ->
                waiting = level
                activity.startActivity(
                    Intent(
                        Settings.ACTION_MANAGE_WRITE_SETTINGS,
                        Uri.fromParts("package", activity.packageName, null)
                    )
                )
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    /**
     * Where Android's slider at [percent] is between the darkest and the brightest. The slider
     * follows the eye, not the light: Android's own curve (BrightnessUtils in its settings).
     */
    private fun lightOfSlider(percent: Int): Float {
        val slider = percent / 100f
        val light = if (slider <= 0.5f) {
            (slider / 0.5f) * (slider / 0.5f)
        } else {
            exp((slider - 0.55991073f) / 0.17883277f) + 0.28466892f
        }
        return (light / 12f).coerceIn(0f, 1f)
    }

    private fun apply(activity: EmulationActivity, level: Int) {
        val value = 1 + (lightOfSlider(level * 100 / LEVELS) * (MAX - 1)).roundToInt()
        dropOverride(activity)
        changedAt = SystemClock.elapsedRealtime()
        val resolver = activity.contentResolver
        Settings.System.putInt(resolver, Settings.System.SCREEN_BRIGHTNESS, value)
        Log.info("[ScreenBrightness] level $level: $value of $MAX")
        handler.removeCallbacksAndMessages(null)
        handler.postDelayed({ checkSecondScreen(activity, value) }, SETTLE_MS)
    }

    /**
     * A second screen may follow the device's brightness or have its own. Its own is set where
     * Android allows it; elsewhere Claudhar's window there asks for the brightness, until the user
     * moves a slider.
     */
    private fun checkSecondScreen(activity: EmulationActivity, value: Int) {
        val percent = (value * 100f / MAX).roundToInt()
        val dual = try {
            Settings.System.getInt(activity.contentResolver, DUAL_SCREEN_KEY, -1)
        } catch (e: SecurityException) {
            -1
        }
        if (dual >= 0 && abs(dual - percent) <= 1) {
            Log.info("[ScreenBrightness] the second screen followed, at $dual%")
            return
        }
        if (dual >= 0) {
            try {
                if (Settings.System.putInt(activity.contentResolver, DUAL_SCREEN_KEY, percent)) {
                    Log.info("[ScreenBrightness] the second screen was set, from $dual%")
                    return
                }
            } catch (e: RuntimeException) {
                // (Android keeps settings that are not its own from apps)
                Log.info("[ScreenBrightness] the second screen's setting is closed: ${e.message}")
            }
        }
        if (activity.isDestroyed ||
            !activity.secondaryDisplayManager.setBrightness(value.toFloat() / MAX)
        ) {
            return
        }
        Log.info("[ScreenBrightness] the second screen is set by its window, setting was $dual")
        observer = object : ContentObserver(handler) {
            override fun onChange(selfChange: Boolean, uri: Uri?) {
                val ours = SystemClock.elapsedRealtime() - changedAt < 2 * SETTLE_MS
                if (!ours && uri?.lastPathSegment?.contains("brightness") == true) {
                    dropOverride(activity)
                }
            }
        }.also {
            activity.applicationContext.contentResolver
                .registerContentObserver(Settings.System.CONTENT_URI, true, it)
        }
    }

    /** The second screen's brightness is the device's again; also as [activity] ends. */
    fun dropOverride(activity: EmulationActivity) {
        observer?.let {
            activity.applicationContext.contentResolver.unregisterContentObserver(it)
            observer = null
            activity.secondaryDisplayManager.setBrightness(-1f)
        }
    }
}
