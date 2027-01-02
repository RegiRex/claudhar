// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

package org.citra.citra_emu.features.settings.model.view

import androidx.annotation.StringRes
import org.citra.citra_emu.R
import org.citra.citra_emu.activities.EmulationActivity
import org.citra.citra_emu.features.settings.model.AbstractSetting
import org.citra.citra_emu.utils.HomeMenu

/**
 * ViewModel abstraction for an Item in the RecyclerView powering SettingsFragments.
 * Each one corresponds to a [AbstractSetting] object, so this class's subclasses
 * should vaguely correspond to those subclasses. There are a few with multiple analogues
 * and a few with none (Headers, for example, do not correspond to anything in the ini
 * file.)
 */
abstract class SettingsItem(
    var setting: AbstractSetting<*>?,
    val nameId: Int,
    val descriptionId: Int
) {
    abstract val type: Int

    open val isEditable: Boolean
        get() {
            if (!isLockedByGame) return true
            return setting?.isRuntimeEditable ?: false
        }

    open var isEnabled: Boolean = true

    @StringRes open var disabledMessage: Int =
        R.string.setting_disabled_description_incompatible_setting

    val isActive: Boolean
        get() {
            return this.isEditable && this.isEnabled
        }

    companion object {
        /**
         * Claudhar: whether a game in use locks the settings it cannot take while it runs. The
         * 3DS HOME Menu is no such game, alone or beside one it paused: the core keeps what it
         * started with (Config, `while_running`) and takes the change at its next start. Any
         * thread.
         */
        val isLockedByGame: Boolean
            get() = EmulationActivity.isRunning() && !HomeMenu.isRunning

        const val TYPE_HEADER = 0
        const val TYPE_SWITCH = 1
        const val TYPE_SINGLE_CHOICE = 2
        const val TYPE_SLIDER = 3
        const val TYPE_SUBMENU = 4
        const val TYPE_STRING_SINGLE_CHOICE = 5
        const val TYPE_DATETIME_SETTING = 6
        const val TYPE_RUNNABLE = 7
        const val TYPE_INPUT_BINDING = 8
        const val TYPE_STRING_INPUT = 9
        const val TYPE_FLOAT_INPUT = 10
        const val TYPE_MULTI_CHOICE = 11
    }
}
