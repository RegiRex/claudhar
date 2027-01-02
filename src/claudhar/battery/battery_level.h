// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The battery level a 3DS program is told, from the charge of the device Claudhar runs on. The
// HOME Menu draws it as 4, 3 or 2 blue bars, one red bar, or one that blinks; it has no single
// bar in blue. A 3DS changes at 60, 30, 10 and 5%; these steps are the owner's choice, made for
// the bars to stand for about as much charge each. No dependency on the core, for the tests.

#pragma once

#include "common/common_types.h"

namespace Claudhar::Battery {

/// The charge in whole percent at which each level begins.
struct Thresholds {
    /// 4 bars: above 85%, so that "full" means nearly full
    static constexpr int FULL = 86;
    /// 3 bars: from half the charge
    static constexpr int THREE_BARS = 50;
    /// 2 bars: from 15%, below which the battery counts as low
    static constexpr int TWO_BARS = 15;
    /// One steady red bar. At 5% and below it blinks, as on a 3DS
    static constexpr int ONE_BAR = 6;
};

/// Returns the level from 1 (blinking) to 5 (full), the values of Service::PTM::ChargeLevels.
/// Any thread; pure.
constexpr u8 LevelForPercent(int percent) {
    if (percent >= Thresholds::FULL) {
        return 5;
    }
    if (percent >= Thresholds::THREE_BARS) {
        return 4;
    }
    if (percent >= Thresholds::TWO_BARS) {
        return 3;
    }
    return percent >= Thresholds::ONE_BAR ? 2 : 1;
}

} // namespace Claudhar::Battery
