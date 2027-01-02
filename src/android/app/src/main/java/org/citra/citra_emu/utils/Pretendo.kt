// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import android.widget.Toast
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import androidx.lifecycle.lifecycleScope
import androidx.preference.PreferenceManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.citra.citra_emu.CitraApplication
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R
import org.citra.citra_emu.features.settings.model.BooleanSetting
import org.citra.citra_emu.features.settings.model.CitraSettings
import org.citra.citra_emu.features.settings.ui.SettingsActivity
import org.citra.citra_emu.features.settings.utils.SettingsFile

/**
 * What Pretendo Network needs of Claudhar beside Nimbus: the settings it does not work without,
 * which are set when Nimbus is installed and looked at before something of Pretendo's opens, and
 * the console's registration, which the core does by itself (src/claudhar/friends_sign_in). The
 * user is told here what is in the way of either, and can always go on.
 */
object Pretendo {
    /** A setting Pretendo Network does not work without, and how it has to be. */
    private enum class Need(val setting: BooleanSetting, val title: Int, val value: Boolean) {
        /** With the other console type Pretendo refuses the console: 022-2932 */
        CONSOLE_TYPE(
            BooleanSetting.TOGGLE_UNIQUE_DATA_CONSOLE_TYPE,
            R.string.toggle_unique_data_console_type,
            false
        ),

        /** The registration, and the console's own modules in the HOME Menu */
        HOME_MENU_ONLINE(
            BooleanSetting.HOME_MENU_ONLINE,
            R.string.claudhar_home_menu_online,
            true
        ),

        /** Pretendo's guide asks for it: without the console's own modules no game goes online */
        ONLINE_MODULES(
            BooleanSetting.REQUIRED_ONLINE_LLE_MODULES,
            R.string.enable_required_online_lle_modules,
            true
        )
    }

    // Of Claudhar::FriendsSignIn::Status
    private const val RUNNING = 1
    private const val FAILED = 3

    private const val POLL_MS = 500L
    private const val WATCH_POLLS = 300
    private const val ERROR_PART = 10_000

    /** The settings that were wrong when the user last chose to go on with them */
    private const val PREF_ACCEPTED = "ClaudharPretendoSettingsAccepted"

    private const val PREF_HAS_ACCOUNT = "ClaudharPretendoHasAccount"
    private const val WEBSITE = "https://pretendo.network/account/register"

    /** The settings of each program that makes up the way to Pretendo, where it has its own. */
    private fun programSettings(): List<CitraSettings> = HomeMenu.pretendoPrograms().map {
        CitraSettings().apply { SettingsFile.loadCustomSettings(this, String.format("%016X", it)) }
    }

    /**
     * The settings that are wrong, in general or in the Per-Application Settings of the HOME Menu,
     * Nimbus or System Settings. Those of games are the user's own affair. IO thread.
     */
    private fun wrongSettings(): List<Need> {
        val programs = programSettings()
        return Need.entries.filter { need ->
            CitraSettings.activeSettings.getGlobalOrDefault(need.setting) != need.value ||
                programs.any {
                    it.hasOverride(need.setting) && it.get(need.setting) != need.value
                }
        }
    }

    /**
     * Sets all settings as Pretendo needs them and returns those that were changed, as lines to
     * show. They count from the next start of a program. [activity] is the one in front: open
     * settings keep a copy, which would undo it. UI thread.
     */
    suspend fun applySettings(activity: Activity): String {
        val wrong = withContext(Dispatchers.IO) { wrongSettings() }
        if (wrong.isEmpty()) {
            return ""
        }
        val active = CitraSettings.activeSettings
        val open = (activity as? SettingsActivity)?.editingSettings
        for (need in wrong) {
            active.setGlobal(need.setting, need.value)
            open?.setGlobal(need.setting, need.value)
        }
        withContext(Dispatchers.IO) {
            // (Writes all general settings, which the app has read long before it gets here)
            SettingsFile.saveGlobalFile(active)
            for (program in programSettings()) {
                val own = wrong.filter { program.hasOverride(it.setting) }
                if (own.isNotEmpty()) {
                    own.forEach { program.clearOverride(it.setting) }
                    SettingsFile.saveCustomFile(program)
                }
            }
        }
        if (active.gameId in HomeMenu.pretendoPrograms().map { String.format("%016X", it) }) {
            wrong.forEach { active.clearOverride(it.setting) }
        }
        Log.info("[Pretendo] set ${wrong.joinToString { "${it.name}=${it.value}" }}")
        return describe(activity, wrong)
    }

    /**
     * Once Nimbus is installed: how to go on to an account, and which settings were changed
     * ([changes], may be empty). Calls [next] when it is closed. UI thread.
     */
    fun explainNextSteps(activity: Activity, changes: String, next: () -> Unit) {
        val steps = activity.getString(
            R.string.claudhar_pretendo_next_steps,
            activity.getString(R.string.claudhar_pretendo_account_steps)
        )
        val message = if (changes.isEmpty()) {
            steps
        } else {
            steps + "\n\n" + activity.getString(R.string.claudhar_pretendo_settings_set, changes)
        }
        MaterialAlertDialogBuilder(activity)
            .setTitle(R.string.claudhar_pretendo_next_steps_title)
            .setMessage(message)
            .setPositiveButton(android.R.string.ok, null)
            .setOnDismissListener { next() }
            .show()
    }

    /**
     * Before the page where an account is linked: that it is best made on Pretendo's website and
     * confirmed first, as making it on the 3DS was seen to fail (022-2402). Calls [goOn], at once
     * when the user has said before that there is an account. UI thread.
     */
    fun askForAccount(activity: Activity, goOn: () -> Unit) {
        val preferences = PreferenceManager.getDefaultSharedPreferences(activity)
        if (preferences.getBoolean(PREF_HAS_ACCOUNT, false)) {
            goOn()
            return
        }
        MaterialAlertDialogBuilder(activity)
            .setTitle(R.string.claudhar_pretendo_account)
            .setMessage(R.string.claudhar_pretendo_account_steps)
            .setPositiveButton(R.string.claudhar_pretendo_account_have) { _, _ ->
                preferences.edit().putBoolean(PREF_HAS_ACCOUNT, true).apply()
                goOn()
            }
            .setNeutralButton(R.string.claudhar_pretendo_account_make) { _, _ ->
                try {
                    activity.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(WEBSITE)))
                } catch (e: ActivityNotFoundException) {
                    Toast.makeText(activity, WEBSITE, Toast.LENGTH_LONG).show()
                }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    /** One line for each of [needs], with what it has to be. */
    private fun describe(activity: Activity, needs: List<Need>): String =
        needs.joinToString("\n") {
            activity.getString(
                if (it.value) R.string.claudhar_pretendo_on else R.string.claudhar_pretendo_off,
                activity.getString(it.title)
            )
        }

    private fun key(needs: List<Need>) = needs.joinToString(",") { it.name }

    private fun accepted(): String? =
        PreferenceManager.getDefaultSharedPreferences(CitraApplication.appContext)
            .getString(PREF_ACCEPTED, null)

    /**
     * Before a program runs, on its thread: the registration starts from nothing, and for the
     * [menu] the core is told whether Miiverse has to wait for a warning about settings.
     */
    fun prepareRun(menu: Boolean) {
        val wrong = if (menu) wrongSettings() else emptyList()
        NativeLibrary.pretendoPrepare(wrong.isNotEmpty() && key(wrong) != accepted())
    }

    /**
     * Warns of settings Pretendo does not work with, and calls one of these: [goOn] if there are
     * none or the user wants to go on with them, which is not asked again for the same ones;
     * [changed] once they are set right; or [cancelled]. UI thread.
     */
    fun checkSettings(
        activity: AppCompatActivity,
        goOn: () -> Unit,
        changed: () -> Unit,
        cancelled: () -> Unit = {}
    ) {
        activity.lifecycleScope.launch {
            val wrong = withContext(Dispatchers.IO) { wrongSettings() }
            if (wrong.isEmpty() || key(wrong) == accepted()) {
                goOn()
                return@launch
            }
            MaterialAlertDialogBuilder(activity)
                .setTitle(R.string.claudhar_pretendo_settings)
                .setMessage(
                    activity.getString(
                        R.string.claudhar_pretendo_settings_wrong,
                        describe(activity, wrong)
                    )
                )
                .setPositiveButton(R.string.claudhar_pretendo_settings_fix) { _, _ ->
                    activity.lifecycleScope.launch {
                        applySettings(activity)
                        changed()
                    }
                }
                .setNeutralButton(R.string.claudhar_pretendo_open_anyway) { _, _ ->
                    PreferenceManager.getDefaultSharedPreferences(activity).edit()
                        .putString(PREF_ACCEPTED, key(wrong)).apply()
                    goOn()
                }
                .setNegativeButton(android.R.string.cancel) { _, _ -> cancelled() }
                .setOnCancelListener { cancelled() }
                .show()
        }
    }

    /**
     * Waits for the console's registration, which the core is at: [goOn] once it is done or not
     * needed, or if the user does not want to wait or goes on without it; else [cancelled].
     * UI thread.
     */
    fun awaitSignIn(activity: AppCompatActivity, goOn: () -> Unit, cancelled: () -> Unit) {
        when (NativeLibrary.getFriendsSignInStatus()) {
            RUNNING -> {
                var job: Job? = null
                val dialog = MaterialAlertDialogBuilder(activity)
                    .setTitle(R.string.claudhar_pretendo_sign_in)
                    .setMessage(R.string.claudhar_pretendo_signing_in)
                    .setNeutralButton(R.string.claudhar_pretendo_open_anyway) { _, _ ->
                        job?.cancel()
                        goOn()
                    }
                    .setNegativeButton(android.R.string.cancel) { dialog, _ -> dialog.cancel() }
                    .setOnCancelListener {
                        job?.cancel()
                        cancelled()
                    }
                    .show()
                job = activity.lifecycleScope.launch {
                    while (NativeLibrary.getFriendsSignInStatus() == RUNNING) {
                        delay(POLL_MS)
                    }
                    dialog.dismiss()
                    awaitSignIn(activity, goOn, cancelled)
                }
            }

            FAILED -> showFailure(activity, goOn, cancelled) {
                awaitSignIn(activity, goOn, cancelled)
            }

            else -> goOn()
        }
    }

    /**
     * Tells that the console is not registered, with the console's error code if there is one.
     * [again] is called once a new try has begun. UI thread.
     */
    private fun showFailure(
        activity: AppCompatActivity,
        goOn: () -> Unit,
        cancelled: () -> Unit,
        again: () -> Unit
    ): AlertDialog {
        val error = NativeLibrary.getFriendsSignInError()
        val message = if (error == 0) {
            activity.getString(R.string.claudhar_pretendo_not_registered)
        } else {
            activity.getString(
                R.string.claudhar_pretendo_not_registered_code,
                String.format("%03d-%04d", error / ERROR_PART, error % ERROR_PART)
            )
        }
        return MaterialAlertDialogBuilder(activity)
            .setTitle(R.string.claudhar_pretendo_sign_in_failed)
            .setMessage(message)
            .setPositiveButton(R.string.claudhar_pretendo_try_again) { _, _ ->
                activity.lifecycleScope.launch {
                    NativeLibrary.retryFriendsSignIn()
                    // (The core begins with its next tick)
                    var polls = 0
                    while (NativeLibrary.getFriendsSignInStatus() == FAILED && polls++ < 10) {
                        delay(POLL_MS)
                    }
                    again()
                }
            }
            .setNeutralButton(R.string.claudhar_pretendo_open_anyway) { _, _ -> goOn() }
            .setNegativeButton(android.R.string.cancel) { _, _ -> cancelled() }
            .setOnCancelListener { cancelled() }
            .show()
    }

    /**
     * Over the console's own System Settings, where an account is linked: tells if the console
     * could not be registered while they run. Silent otherwise. UI thread.
     */
    fun watchSignIn(activity: AppCompatActivity) {
        activity.lifecycleScope.launch {
            repeat(WATCH_POLLS) {
                if (NativeLibrary.getFriendsSignInStatus() == FAILED) {
                    showFailure(activity, {}, {}) { watchSignIn(activity) }
                    return@launch
                }
                delay(POLL_MS)
            }
        }
    }
}
