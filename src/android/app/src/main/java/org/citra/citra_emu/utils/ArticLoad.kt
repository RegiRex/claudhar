// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// What the loading of a program from a 3DS is doing (Artic Setup Tool and Artic Base), which can
// take minutes: the core tells each step, the loading card shows it with a Cancel button, and a
// failure is explained by how far it came.

package org.citra.citra_emu.utils

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import org.citra.citra_emu.R

object ArticLoad {
    // Loader::Apploader_Artic::PrefetchStage
    private const val CONNECTING = 0
    private const val SYSTEM_DATA = 1
    private const val PROGRAM = 2
    private const val INCOMPATIBLE = 4

    /** A step: what it is about, and what is done of [total], which is 0 where unknown. */
    data class State(val stage: Int, val done: Int, val total: Int) {
        /** Whether the 3DS is still being waited for, so that Cancel has something to end. */
        val isCancellable get() = stage <= PROGRAM
    }

    private val _state = MutableStateFlow<State?>(null)

    /** The newest step, null before the first. */
    val state = _state.asStateFlow()

    /** Whether [path] is a program on a 3DS. */
    fun isArtic(path: String) = path.startsWith("artic")

    /** Something is about to run, which may be loaded from a 3DS. Its emulation thread. */
    fun reset() {
        _state.value = null
    }

    /** The core's next step. Emulation thread. */
    fun update(stage: Int, done: Int, total: Int) {
        _state.value = State(stage, done, total)
    }

    /** The loading card's line for [state]. */
    fun text(context: Context, state: State): String = context.getString(
        when (state.stage) {
            CONNECTING -> R.string.claudhar_artic_connecting
            SYSTEM_DATA -> R.string.claudhar_artic_system_data
            PROGRAM -> R.string.claudhar_artic_program
            else -> R.string.loading
        }
    )

    /** Why it failed, by the last step. */
    fun failure(context: Context): String = context.getString(
        when (state.value?.stage) {
            null, CONNECTING -> R.string.claudhar_artic_not_reached
            SYSTEM_DATA, PROGRAM -> R.string.claudhar_artic_lost
            INCOMPATIBLE -> R.string.claudhar_artic_incompatible
            else -> R.string.claudhar_artic_refused
        }
    )
}
