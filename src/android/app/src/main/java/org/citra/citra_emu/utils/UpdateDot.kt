// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.content.Context
import android.os.SystemClock
import androidx.preference.PreferenceManager
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.launch
import org.citra.citra_emu.BuildConfig
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.features.settings.model.BooleanSetting
import org.citra.citra_emu.features.settings.model.CitraSettings
import org.citra.citra_emu.features.updatechecker.UpdateChecker

/**
 * The dot on the 3DS HOME Menu's Notifications, which stands for a newer Claudhar alone: it is
 * there from when one is found until the user opens Notifications or has installed it. What was
 * found is kept, as the menu may ask for its notifications before a new check has its answer.
 * All of it on the UI thread.
 */
object UpdateDot {
    private const val PREF_FOUND = "ClaudharUpdateFound"
    private const val PREF_SEEN = "ClaudharUpdateSeen"

    /** The time between two checks, for menus that are opened again and again */
    private const val CHECK_AGAIN_MS = 60 * 60 * 1000L

    // A check outlives the activity that asked for it
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var checkedAt: Long? = null

    /** The menu comes to the front: shows what is known, and looks for a newer Claudhar. */
    fun refresh(context: Context) {
        show(context)
        val now = SystemClock.elapsedRealtime()
        if (BuildConfig.DEBUG || BuildUtil.isGooglePlayBuild ||
            !CitraSettings.activeSettings.getGlobalOrDefault(BooleanSetting.CHECK_FOR_UPDATES) ||
            checkedAt?.let { now - it < CHECK_AGAIN_MS } == true
        ) {
            return
        }
        checkedAt = now
        scope.launch {
            try {
                UpdateChecker.check(context)
                remember(context)
                show(context)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                checkedAt = null // Without a connection: again when the menu comes back
                Log.warning("[UpdateDot] The check failed: $e")
            }
        }
    }

    /** The user opened Notifications, whose check has just ended. */
    fun looked(context: Context) {
        remember(context)
        val preferences = PreferenceManager.getDefaultSharedPreferences(context)
        preferences.edit().putString(PREF_SEEN, preferences.getString(PREF_FOUND, null)).apply()
        show(context)
    }

    /**
     * Keeps what the last check found, with the version that it is newer than: once that is not
     * the installed one any more, it says nothing.
     */
    private fun remember(context: Context) {
        val found = UpdateChecker.available.value?.let {
            "${UpdateChecker.installedVersion} ${it.name} ${it.uploaded}"
        }
        PreferenceManager.getDefaultSharedPreferences(context).edit()
            .putString(PREF_FOUND, found)
            .apply()
    }

    private fun show(context: Context) {
        val preferences = PreferenceManager.getDefaultSharedPreferences(context)
        val found = preferences.getString(PREF_FOUND, null)
        NativeLibrary.homeMenuSetUpdateUnseen(
            found != null && found.startsWith("${UpdateChecker.installedVersion} ") &&
                found != preferences.getString(PREF_SEEN, null)
        )
    }
}
