// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Decides whether the model of the console's GPU time may hold the game back.
//
// With "Simulate 3DS GPU Timings" on, the game is told that its drawing is done as late as a
// real console's GPU would have finished it. A game that draws a lot is then told after the
// VBlank it was aiming for and leaves that frame out, as it does on the console: Xenoblade
// showed 21 of its 30 frames a second in battle on a host that was idle for half of every
// frame. That only costs frames. So while the host has room, a completion is told no later
// than shortly before the next VBlank. While the host has no room (the emulation is behind
// its speed limit, as it always is under turbo) the model is left alone: it is then what lets
// the game shed frames instead of the emulation slowing down.
//
// Room is judged from how long the frame limiter waited, over stretches of 30 VBlanks. A
// stretch shorter than it would take at full speed (turbo, or a limit above 100%) is judged
// by the host's work against the full-speed time instead: turbo never leaves the limiter time
// to wait, yet a host that would be idle for much of every frame at full speed has room, and
// holding completions there only lowers how far above full speed the game runs. Going
// back to holding completions is only tried when the work the host did, scaled up to the
// frame rate the game had when completions were last held, would still leave room; a try
// that fails soon makes the next one wait longer, so the two states do not alternate.
// A stretch that ran at its speed limit kept up however little the limiter waited: on the
// Thor the waiting can move into presentation for a second at a time, and a stall followed
// by the limiter's catch-up also leaves it little to wait, neither of which is a lack of room.
//
// Holding completions can cost more than the scaled work foretells: in Luigi's Mansion: Dark
// Moon under turbo on the Thor, held completions filled the GPU from 61-85% of work, the
// model was given the pace back within two seconds, and the two states took turns about
// eight times a minute. So a return that fails also lowers the work it may be tried from,
// to a share of the work the failed one was tried at; the bar climbs back a little with
// every stretch, since the scene that failed does not last.
//
// All of it is called by the emulation thread only. Nothing here allocates or logs.

#pragma once

#include <chrono>
#include <optional>
#include "common/common_types.h"

namespace Claudhar::Pacing {

class CompletionPace {
public:
    /// What a stretch of VBlanks ended with, when the state changed in it: for one log line.
    struct Change {
        bool model_sets_pace; ///< The state from now on
        float work;           ///< Share of the stretch's time the host was not waiting
        float frame_rate;     ///< The game's frames per VBlank in the stretch
    };

    /// VBlanks in a stretch.
    static constexpr u32 WINDOW = 30;
    /// A completion is told at least this long before the VBlank: the service adds its own
    /// time to it (up to 1 ms) and the game's thread has to run before the VBlank comes.
    static constexpr u64 GUARD_NS = 1'500'000;

    /// A VBlank ended: `wall` passed since the one before, of which the frame limiter waited
    /// `waited`; the game has swapped the top screen's buffers `game_frames` times in all.
    /// `full_speed` is how long a VBlank lasts at 100% speed and `at_limit` how long at the
    /// speed limit (0: judge by `wall` alone). Returns the change of state, if this VBlank
    /// ended a stretch that brought one.
    std::optional<Change> NoteVBlank(std::chrono::nanoseconds wall, std::chrono::nanoseconds waited,
                                     u64 game_frames, std::chrono::nanoseconds full_speed = {},
                                     std::chrono::nanoseconds at_limit = {});

    /// The delay to tell a completion after, given the delay the model asks for and the time
    /// left until the next VBlank (0 when that is not known). Counts what it shortens.
    [[nodiscard]] u64 Pace(u64 delay_ns, u64 ns_to_vblank);

    /// Whether the model is left alone (the host has no room).
    [[nodiscard]] bool ModelSetsPace() const {
        return model_sets_pace;
    }

    /// Completions shortened since the last call and the time taken off them, for the log.
    struct Shortened {
        u32 count;
        u64 total_ns;
    };
    [[nodiscard]] Shortened TakeShortened();

    /// Forgets the stretch in progress: after a pause, whose time is not the host's work.
    void Restart();

private:
    /// The share of a stretch's time the limiter has to wait for the host to count as keeping
    /// up; below it the emulation is behind its speed limit or about to be.
    static constexpr float KEEPING_UP = 0.03f;
    /// The work the host may have, scaled to the frame rate with completions held, for
    /// holding them to be tried again.
    static constexpr float ROOM = 0.85f;
    /// Stretches in a row that speak for a change before it is made, to begin with.
    static constexpr u32 STRETCHES = 2;
    /// A return to holding completions that lasts fewer stretches than this failed: the
    /// next one needs twice as many stretches with room, up to MAX_STRETCHES.
    static constexpr u32 SETTLED = 8;
    static constexpr u32 MAX_STRETCHES = 128;
    /// After a return that failed, the next is tried only from this share of the scaled work
    /// the failed one was tried at.
    static constexpr float AFTER_FAILED = 0.8f;
    /// What the bar for a return climbs back towards ROOM in every stretch the model sets
    /// the pace: from the lowest bar that is about a minute at full speed.
    static constexpr float RECOVERY = 0.005f;

    /// What the game's frame rate would be with completions held: the rate it last had in
    /// that state, or else the next of the rates games aim for above the one it has now.
    [[nodiscard]] float FullRate(float rate) const;

    bool model_sets_pace = false;
    bool started = false; ///< A VBlank has been noted since the last Restart
    u32 vblanks = 0;      ///< VBlanks of the stretch so far
    std::chrono::nanoseconds wall{};
    std::chrono::nanoseconds waited{};
    std::chrono::nanoseconds full{};  ///< The stretch's VBlanks at full speed
    std::chrono::nanoseconds limit{}; ///< The stretch's VBlanks at the speed limit
    u64 first_game_frames = 0;        ///< The game's frame count when the stretch began
    u32 for_change = 0;               ///< Stretches in a row that spoke for the other state
    u32 needed = STRETCHES;           ///< Such stretches needed to go back to holding completions
    /// Stretches since completions were last held again. The state a game starts in is not
    /// a return that could fail, so it counts as settled from the start.
    u32 held_stretches = SETTLED;
    float held_rate = 0.f; ///< Frames per VBlank in the last stretch held with room
    float room = ROOM;     ///< The scaled work a return to holding completions is tried below
    float tried_at = ROOM; ///< The scaled work the last return was tried at
    Shortened shortened{};
};

} // namespace Claudhar::Pacing
