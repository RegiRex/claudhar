// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Claudhar: how long a button press takes to reach the screen, measured on the device, toward
// runahead. Three threads each note one step of one press at a time: the emulation thread when
// the HID service hands a new press to the game, the thread that composes the screens when the
// first image after it is queued for the main window, and the present thread when that image is
// handed to the display and when the display reports it shown. A press that comes while one is
// being followed is not followed. Every SAMPLES presses the log gets a line with the times from
// press to image and from press to display, so a test can tell how much of the lag is the
// emulator's own and how much the game's frames. The game's own frames of lag are not seen here:
// the image measured is the first composed after the press, whether or not it shows the press.
// Touches are followed apart from buttons, to the second window, which has the touch screen on
// devices with two displays. That window gets no times from its display, so its line ends where
// the image is handed over.

#pragma once

#include "common/common_types.h"

namespace Common::InputLatency {

/// What is followed: buttons to the main window's image, touches to the second window's
enum class Input : u32 { Button = 0, Touch = 1 };

/// Emulation thread (HID's pad update): a button newly pressed is in the game's shared memory.
/// Starts following it unless a press is followed already. Cheap: one atomic load when one is.
void NotePress(Input input);

/// Thread that composes the screens: the window's image with this present id (not 0) was
/// queued for the display. The first one after a followed press becomes the one awaited.
void NoteComposed(Input input, u32 present_id);

/// Present thread: the image with this present id was handed to the display (vkQueuePresentKHR
/// returned). Ends a press where the display reports no times (`timed` false).
void NoteHandedOver(Input input, u32 present_id, bool timed);

/// Main window's present thread: the display reports the image with this id shown at
/// `display_time_ns` (CLOCK_MONOTONIC, as std::chrono::steady_clock on Android and Linux). An id
/// past the awaited one ends the press with the hand-over time: the awaited image was replaced
/// unshown.
void NoteShown(u32 present_id, u64 display_time_ns);

} // namespace Common::InputLatency
