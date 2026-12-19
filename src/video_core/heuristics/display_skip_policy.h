// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Claudhar: Skip Images the Display Cannot Show. Above full speed a game can finish more frames
// than its display refreshes: Xenoblade at 1000% finishes 300 a second for a 120 Hz display on
// the AYN Thor, where every one handed over made the display's images run out about 700 times a
// second and the top screen flashed black now and then. Capped at 400%, 120 a second, it never
// flashed. This decides, for one window at each VBlank whose screens are to be composed, whether
// the picture goes to the display or is let go unshown, so that at most about one image per
// refresh is handed over, and none while the display has no image free. Only what is shown is
// left out: every draw of the game has run before this is asked, and the next VBlank composes
// the newest picture. Pure C++, without Vulkan, for headless tests.

#pragma once

#include <chrono>
#include "common/common_types.h"

namespace VideoCore {

class DisplaySkipPolicy {
public:
    struct Thresholds {
        /// The share of the display's refresh period, in sixteenths, that has to pass after an
        /// image was handed over before the next is. Pictures are composed at emulated VBlanks,
        /// 1.7 ms apart at 1000%: waiting the whole period would hand over the first VBlank after
        /// it, on average half a VBlank late, and show fewer images than the display refreshes.
        /// Fifteen sixteenths keeps the average spacing at about one refresh.
        static constexpr s64 PERIOD_SIXTEENTHS = 15;
    };

    struct Inputs {
        /// The setting is on
        bool enabled{};
        /// The speed limit is above 100%, or there is none (turbo)
        bool above_full_speed{};
        /// The display has an image free to draw into now (always, where pictures are copied
        /// into its images instead)
        bool image_free{};
        /// The display's refresh period; zero where it is not known
        std::chrono::nanoseconds refresh_period{};
        std::chrono::steady_clock::time_point now{};
    };

    /// Whether this VBlank's picture is handed to the display. Called on the thread that
    /// composes the screens, once per window and VBlank; touches only the time of the last
    /// image handed over. At full speed or below, or with the setting off, every one is.
    [[nodiscard]] bool Show(const Inputs& in) noexcept {
        if (!in.enabled || !in.above_full_speed) {
            Reset();
            return true;
        }
        if (!in.image_free) {
            return false;
        }
        if (has_last && in.refresh_period.count() > 0 &&
            in.now - last_shown < in.refresh_period * Thresholds::PERIOD_SIXTEENTHS / 16) {
            return false;
        }
        last_shown = in.now;
        has_last = true;
        return true;
    }

    /// Forgets the last image handed over: the next picture is shown at once. Done whenever the
    /// speed comes down to 100% or the setting is off, which covers loading a state (the speed
    /// is not changed by one, and the time kept is less than a refresh old at worst).
    void Reset() noexcept {
        has_last = false;
    }

private:
    std::chrono::steady_clock::time_point last_shown{};
    bool has_last{};
};

} // namespace VideoCore
