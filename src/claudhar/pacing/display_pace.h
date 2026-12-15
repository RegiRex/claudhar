// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The time the display should show each image at, for "Pace Frames to the Display".
//
// With V-Sync on, an image is shown at the first refresh after it reaches the display. The
// game's images arrive when the emulation happens to finish them, a few milliseconds early
// or late from one to the next, so on a 120 Hz screen a 60 fps game's frames stay up for one,
// two or three refreshes instead of two each (0.1.5 measured gaps of 8, 17, 25 and 33 ms).
// Here each image gets a time of its own instead, which the present window passes on with
// VK_GOOGLE_display_timing: the display holds the image until then.
//
// The times follow the game's clock, not the arrivals. An "ideal" time moves on by the
// emulated time between two images (the VBlanks between them, at the speed limit). Each
// image is asked for a whole number of refreshes after the one before: the number nearest
// the game's time between the two, one more or one fewer only once the times asked for have
// moved more than half a refresh ahead of the ideal time or three quarters behind it. So a
// 60 fps game on a 120 Hz screen gets two refreshes a frame, a 30 fps game four, and where
// the two rates do not divide (59.83 VBlanks a second against 60 or 120 refreshes, or a
// 90 Hz screen) the remainder shows as one longer or shorter frame when it is due instead
// of at random; the band is wider than one refresh so that an ideal time near its edge
// does not flip the count back and forth. Images are asked for a little after they are
// expected to arrive, and the ideal time is pulled slowly towards the arrivals, so a stall
// moves the schedule over half a second instead of leaving every later image late. Far off
// either way, the pacing starts again from the image at hand.
//
// One object per window, used by that window's present thread only. It reads no clock and
// no settings: the caller passes the time, so the host tests can drive it.

#pragma once

#include "common/common_types.h"

namespace Claudhar::Pacing {

class DisplayPace {
public:
    /// What happened to the images since the last TakeCounts.
    struct Counts {
        u32 paced = 0;    ///< Given a time ahead of their arrival
        u32 late = 0;     ///< Arrived after their time: shown at the next refresh
        u32 restarts = 0; ///< The pacing started again from this image
    };

    /// The time, in nanoseconds on the clock of `now`, the display should show the image at
    /// that arrives at `now`, `interval` nanoseconds of the game's time (at the speed limit)
    /// after the image before, on a display with a refresh every `refresh` nanoseconds.
    /// 0 means no time: show it as soon as possible. Present thread.
    [[nodiscard]] s64 Next(s64 now, s64 refresh, s64 interval);

    /// The next image starts the pacing again: after a pause or a new swapchain. Present thread.
    void Reset() {
        started = false;
    }

    /// The counts since the last call. Present thread.
    [[nodiscard]] Counts TakeCounts() {
        const Counts taken = counts;
        counts = {};
        return taken;
    }

private:
    /// An image more than this long after the one before starts the pacing again: a pause
    /// or a loading screen, not a frame rate.
    static constexpr s64 LONGEST_INTERVAL = 250'000'000;
    /// How long after its expected arrival an image is asked for, at most: one refresh, but
    /// no more than this, so that a 60 Hz display does not add a whole 16.7 ms.
    static constexpr s64 MOST_SLACK = 9'000'000;
    /// The ideal time moves this part of the way towards the arrivals with each image.
    static constexpr s64 PULL = 32;
    /// Further than this many refreshes from the arrivals, the pacing starts again.
    static constexpr s64 FAR = 3;

    bool started = false; ///< An image to count from has been seen
    s64 ideal = 0;        ///< Where the game's clock puts the latest image, slack included
    s64 last = 0;         ///< The time the image before was asked for
    Counts counts;
};

} // namespace Claudhar::Pacing
