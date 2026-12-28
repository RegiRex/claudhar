// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Run-Ahead with 120 FPS mods on 60 Hz and 120 Hz screens: whatever VBlank the input changes at,
// every image due is shown once, in order, and the frame limiter is told the time between them.

#include <deque>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "video_core/claudhar_image_phase.h"

using VideoCore::ImagePhase;

namespace {

/// Core::RunAheadController's order of events around GPU::VBlankCallback, with time counted in
/// VBlanks: checkpoints, going back `depth` of them, one hidden frame with the new input, and
/// `depth` frames ahead of which the last can be shown.
struct Model {
    ImagePhase phase;
    u32 every;
    u32 depth;
    s64 now{};
    s64 limiter_time{};
    std::vector<s64> shown;
    std::vector<s64> intervals;
    struct Checkpoint {
        s64 now;
        u64 position;
    };
    std::deque<Checkpoint> ring;

    void RunFrame(bool hidden) {
        ++now;
        if (phase.Advance(every) && !hidden) {
            shown.push_back(now);
            intervals.push_back(now - limiter_time);
            limiter_time = now;
        }
    }
    void SyncLimiter() {
        limiter_time = now - phase.SinceShown();
    }
    void Ahead(bool hidden) {
        ring.push_back({now, phase.Position()});
        RunFrame(hidden);
    }
    void Step(bool input_changed) {
        if (ring.size() < depth) {
            Ahead(false);
        } else if (!input_changed) {
            ring.pop_front();
            Ahead(false);
        } else {
            now = ring.front().now;
            phase.GoBackTo(ring.front().position);
            ring.clear();
            RunFrame(true);
            for (u32 i = 0; i < depth; i++) {
                SyncLimiter();
                Ahead(i + 1 < depth);
            }
        }
    }
};

} // Anonymous namespace

TEST_CASE("ImagePhase: Run-Ahead shows every image due once at 120 Hz emulated",
          "[video_core][run_ahead]") {
    for (const u32 every : {1u, 2u}) {
        for (const u32 depth : {1u, 2u}) {
            CAPTURE(every, depth);
            Model model{.phase = {}, .every = every, .depth = depth};
            // Input changes at both kinds of VBlank, alone and several in a row
            u32 pattern = 0xACE1;
            for (int i = 0; i < 2000; i++) {
                pattern = (pattern >> 1) ^ (-(pattern & 1u) & 0xB400u);
                model.Step((pattern & 3) == 0);
            }
            REQUIRE(model.shown.size() == 2000 / every);
            for (std::size_t i = 0; i < model.shown.size(); i++) {
                REQUIRE(model.shown[i] == static_cast<s64>((i + 1) * every));
                REQUIRE(model.intervals[i] == static_cast<s64>(every));
            }
        }
    }
}

TEST_CASE("ImagePhase: Reset starts the pattern over", "[video_core][run_ahead]") {
    ImagePhase phase;
    CHECK_FALSE(phase.Advance(2));
    CHECK(phase.SinceShown() == 1);
    phase.Reset();
    CHECK(phase.SinceShown() == 0);
    CHECK_FALSE(phase.Advance(2));
    CHECK(phase.Advance(2));
    CHECK(phase.Advance(1));
}
