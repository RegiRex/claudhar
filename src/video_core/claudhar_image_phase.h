// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Which VBlanks of the emulated display have their image shown. With a 120 FPS mod the emulated
// display refreshes 120 times a second, and a 60 Hz screen (the RG DDS) shows every second image.
// Run-Ahead goes back to an earlier VBlank and runs from there again, so the place in that
// pattern has to go back with it: left where it was, every change of input moved the pattern by
// one, and an image was shown twice or left out. The time between two images shown is what the
// frame limiter waits by, so what has passed of it at a VBlank is told here too.
//
// Pure C++, for the headless tests. Used by VideoCore::GPU on the emulation thread only.

#pragma once

#include "common/common_types.h"

namespace VideoCore {

class ImagePhase {
public:
    /// At the end of a VBlank period: counts it, and says whether its image is one to show when
    /// one of every `every` is.
    bool Advance(u32 every) noexcept {
        shown_every = every != 0 ? every : 1;
        ++count;
        return SinceShown() == 0;
    }

    /// VBlanks since the last one with an image to show: 0 at that one itself.
    [[nodiscard]] u32 SinceShown() const noexcept {
        return static_cast<u32>(count % shown_every);
    }

    /// The place in the pattern, for a Run-Ahead checkpoint.
    [[nodiscard]] u64 Position() const noexcept {
        return count;
    }

    /// Back to the place a checkpoint was taken at.
    void GoBackTo(u64 position) noexcept {
        count = position;
    }

    /// As at the start of a game or after a save state was loaded.
    void Reset() noexcept {
        *this = {};
    }

private:
    u64 count{};
    u32 shown_every{1};
};

} // namespace VideoCore
