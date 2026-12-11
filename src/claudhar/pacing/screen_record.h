// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Counts what the "Claudhar screen" log line reports: the frames the game itself makes and
// the images handed to the display.
//
// The emulation's speed says how many VBlanks pass, not what the player sees. A game makes a
// frame of its own every one, two or more VBlanks, and it can leave frames out while the
// speed reads 100%; the images presented can be evenly spaced or not. Neither showed in the
// log: it took a capture of the display's own frame times over adb to see that Xenoblade
// made 21 frames a second instead of 30. Here the game's frames are counted in VBlanks, which
// is the game's own clock whatever the speed, and the presents in time.
//
// The game's frames, the VBlanks and the completion figures are written and read by the
// emulation thread only. The presents of each window are written by that window's present
// thread (by the emulation thread when asynchronous presentation is off) and read by the
// emulation thread once per log interval: each figure is one atomic, taken with an exchange,
// so a present is counted in exactly one interval. Nothing here allocates outside the summary.

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <string>
#include "claudhar/pacing/completion_pace.h"
#include "common/common_types.h"

namespace Claudhar::Pacing {

class ScreenRecord {
public:
    using Clock = std::chrono::steady_clock;

    /// The main window and the second screen's.
    static constexpr std::size_t WINDOWS = 2;

    /// A VBlank ended, with the model of the console's GPU time setting the game's pace or
    /// not, and with these completions told early since the VBlank before. Emulation thread.
    void NoteVBlank(bool model_sets_pace, CompletionPace::Shortened shortened);

    /// The game swapped the top screen's buffers: a frame of its own. Emulation thread.
    void NoteGameFrame();

    /// An image was handed to the display of `window` at `now`. That window's present thread.
    void NotePresent(std::size_t window, Clock::time_point now);

    /// The next present of each window is not timed from the one before: after a pause.
    /// Emulation thread.
    void SkipGap();

    /// The line's text for everything since the last call. Emulation thread.
    [[nodiscard]] std::string TakeSummary();

private:
    /// One window's presents. `last` is the time of the latest, 0 for none to time from.
    struct Presents {
        std::atomic<Clock::rep> last{0};
        std::atomic<u32> count{0};
        std::atomic<u32> over_20{0};
        std::atomic<u32> over_40{0};
        std::atomic<u32> over_60{0};
        std::atomic<Clock::rep> longest{0};
    };

    std::array<Presents, WINDOWS> presents;

    u32 vblanks = 0;
    u32 model_vblanks = 0; ///< Of them, with the model setting the pace
    u32 game_frames = 0;
    bool had_frame = false;       ///< A frame to count VBlanks from
    u32 since_frame = 0;          ///< VBlanks since the game's last frame
    std::array<u32, 4> spacing{}; ///< Frames that came 1, 2, 3 and more VBlanks after one
    u32 widest = 0;               ///< The most VBlanks from one frame to the next
    CompletionPace::Shortened shortened{};
};

/// The process's record; see ScreenRecord for who may call what.
ScreenRecord& Screen();

} // namespace Claudhar::Pacing
