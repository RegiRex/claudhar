// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import androidx.core.content.ContextCompat
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.LifecycleOwner
import org.citra.citra_emu.NativeLibrary

/**
 * Tells the core this device's battery charge and whether it is plugged in, for the battery icon
 * of the 3DS HOME Menu and of games. Android sends both at once and then at each change, for as
 * long as the activity it is added to exists. Everything here runs on the UI thread.
 */
class BatteryWatcher(private val context: Context) :
    BroadcastReceiver(),
    DefaultLifecycleObserver {
    /** Starts to listen; Android answers with the state as it is now. */
    override fun onCreate(owner: LifecycleOwner) {
        ContextCompat.registerReceiver(
            context,
            this,
            IntentFilter(Intent.ACTION_BATTERY_CHANGED),
            ContextCompat.RECEIVER_NOT_EXPORTED
        )
    }

    /** Stops listening. */
    override fun onDestroy(owner: LifecycleOwner) {
        context.unregisterReceiver(this)
    }

    /** Hands the state to the core. Plugged in counts as charging, with a full battery too. */
    override fun onReceive(context: Context, intent: Intent) {
        val level = intent.getIntExtra(BatteryManager.EXTRA_LEVEL, -1)
        val scale = intent.getIntExtra(BatteryManager.EXTRA_SCALE, 0)
        if (level < 0 || scale <= 0) {
            return // No battery, or none that Android knows
        }
        NativeLibrary.setBatteryState(
            level.toFloat() / scale,
            intent.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0
        )
    }
}
