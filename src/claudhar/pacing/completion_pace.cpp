// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// See completion_pace.h.

#include <algorithm>
#include <array>
#include <utility>
#include "claudhar/pacing/completion_pace.h"

namespace Claudhar::Pacing {

float CompletionPace::FullRate(float rate) const {
    if (held_rate > 0.f) {
        return held_rate;
    }
    // Frames per VBlank of games at 60, 30, 20 and 15 frames a second. A game the model
    // holds back is somewhere below the rate it aims for.
    static constexpr std::array<float, 4> AIMS = {1.f / 4, 1.f / 3, 1.f / 2, 1.f};
    for (const float aim : AIMS) {
        if (aim >= rate * 1.02f) {
            return aim;
        }
    }
    return 1.f;
}

std::optional<CompletionPace::Change> CompletionPace::NoteVBlank(std::chrono::nanoseconds wall_,
                                                                 std::chrono::nanoseconds waited_,
                                                                 u64 game_frames,
                                                                 std::chrono::nanoseconds full_,
                                                                 std::chrono::nanoseconds limit_) {
    if (!started) {
        // The time before the first VBlank of a stretch is not followed.
        started = true;
        vblanks = 0;
        wall = waited = full = limit = {};
        first_game_frames = game_frames;
        return std::nullopt;
    }
    wall += wall_;
    waited += waited_;
    full += full_;
    limit += limit_;
    if (++vblanks < WINDOW) {
        return std::nullopt;
    }
    // Faster than full speed, the host's idle share is that of the full-speed time: the time
    // it would have left at 100%, the cap the game needs. At or below full speed the stretch
    // is the longer one and this is the limiter's own waiting, as before.
    const auto span = std::max(wall, full);
    const auto busy = std::max(wall - waited, std::chrono::nanoseconds{0});
    const float idle = span.count() > 0
                           ? static_cast<float>(1.0 - static_cast<double>(busy.count()) /
                                                          static_cast<double>(span.count()))
                           : 0.f;
    const float work = 1.f - std::clamp(idle, 0.f, 1.f);
    const float rate = static_cast<float>(game_frames - first_game_frames) / WINDOW;
    // At the speed limit within the share KEEPING_UP allows, the emulation was not behind.
    const bool at_speed =
        limit.count() > 0 && static_cast<double>(wall.count()) <=
                                 static_cast<double>(limit.count()) * (1.0 + KEEPING_UP);
    const bool keeping_up = idle >= KEEPING_UP || at_speed;
    vblanks = 0;
    wall = waited = full = limit = {};
    first_game_frames = game_frames;

    bool change;
    if (!model_sets_pace) {
        ++held_stretches;
        if (keeping_up && rate > 0.f) {
            held_rate = rate;
        }
        if (held_stretches == SETTLED) {
            needed = STRETCHES; // Holding completions has lasted: the next try is a quick one.
        }
        for_change = keeping_up ? 0 : for_change + 1;
        change = for_change >= STRETCHES;
        if (change && held_stretches < SETTLED) {
            needed = std::min(needed * 2, MAX_STRETCHES);
            // Holding cost more than the work foretold: try again only with more room.
            room = std::min(room, tried_at * AFTER_FAILED);
        }
    } else {
        // The host's work grows with the frames the game makes; a game with no frames in the
        // stretch (a loading screen) tells nothing about that, and is scaled as a slow one.
        const float at_full_rate = work * std::max(1.f, FullRate(rate) / std::max(rate, 0.125f));
        room = std::min(ROOM, room + RECOVERY);
        for_change = keeping_up && at_full_rate < room ? for_change + 1 : 0;
        change = for_change >= needed;
        if (change) {
            held_stretches = 0;
            tried_at = at_full_rate;
        }
    }
    if (!change) {
        return std::nullopt;
    }
    for_change = 0;
    model_sets_pace = !model_sets_pace;
    return Change{model_sets_pace, work, rate};
}

u64 CompletionPace::Pace(u64 delay_ns, u64 ns_to_vblank) {
    if (model_sets_pace || delay_ns == 0 || ns_to_vblank == 0 ||
        delay_ns + GUARD_NS <= ns_to_vblank) {
        return delay_ns;
    }
    const u64 paced = ns_to_vblank > GUARD_NS ? ns_to_vblank - GUARD_NS : 0;
    ++shortened.count;
    shortened.total_ns += delay_ns - paced;
    return paced;
}

CompletionPace::Shortened CompletionPace::TakeShortened() {
    return std::exchange(shortened, {});
}

void CompletionPace::Restart() {
    started = false;
    for_change = 0;
}

} // namespace Claudhar::Pacing
