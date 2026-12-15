// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// See display_pace.h.

#include <algorithm>
#include "claudhar/pacing/display_pace.h"

namespace Claudhar::Pacing {

s64 DisplayPace::Next(s64 now, s64 refresh, s64 interval) {
    if (refresh <= 0) {
        return 0; // The display's refresh is not known: nothing to count in.
    }
    const s64 slack = std::min(refresh, MOST_SLACK);

    bool restart = !started || interval <= 0 || interval > LONGEST_INTERVAL;
    if (!restart) {
        ideal += interval;
        // How far the arrivals have moved from where the game's clock expects them. A stall
        // the frame limiter does not make up for shifts every later arrival by its length.
        const s64 error = now + slack - ideal;
        if (error > FAR * refresh || error < -FAR * refresh) {
            restart = true;
        } else {
            ideal += error / PULL;
        }
    }
    if (restart) {
        // This image goes out as it is, and the refreshes are counted from its expected time.
        ++counts.restarts;
        started = true;
        ideal = last = now + slack;
        return 0;
    }

    // The game's time between the two images in refreshes, to the nearest and at least one:
    // two images in one refresh would have the display drop the first. Then a refresh more
    // while the result is over half a refresh ahead of the ideal time, or one fewer while it
    // is over three quarters behind. The error check above bounds both loops.
    s64 target = last + std::max<s64>((interval + refresh / 2) / refresh, 1) * refresh;
    while (ideal - target > refresh / 2) {
        target += refresh;
    }
    while (target - ideal > refresh * 3 / 4 && target - refresh > last) {
        target -= refresh;
    }
    last = target;
    if (target <= now) {
        ++counts.late;
    } else {
        ++counts.paced;
    }
    return target;
}

} // namespace Claudhar::Pacing
