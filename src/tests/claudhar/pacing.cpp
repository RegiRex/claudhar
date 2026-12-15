// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests the completion pace and the screen record with made-up times, so that they are
// checked without a device: a completion is shortened only when it would reach past the
// VBlank and only while the host has room; the model of the console's GPU time is left alone
// after two stretches without waiting and held again once the host's work, scaled to the
// frame rate the game would have, leaves room; a return that fails soon makes the next one
// wait longer; and the screen line counts the game's frames in VBlanks and each window's
// presents in time, each in exactly one interval. The display pace (0.1.9) gives a 60 fps
// game two refreshes a frame on a 120 Hz display whatever the arrivals' jitter, a 30 fps
// game four, puts the remainder of 59.83 against 60 into single longer frames, follows a
// stall without leaving every later image late, and starts again after a pause.

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/pacing/completion_pace.h"
#include "claudhar/pacing/display_pace.h"
#include "claudhar/pacing/screen_record.h"

using namespace std::chrono_literals;
using Claudhar::Pacing::CompletionPace;
using Claudhar::Pacing::DisplayPace;
using Claudhar::Pacing::ScreenRecord;

namespace {

/// The game's frames so far, kept across stretches for one pace.
struct Game {
    CompletionPace pace;
    u64 frames = 0;

    /// One stretch of VBlanks of 16 ms each, of which the limiter waited `waited`, with
    /// `frames_in_stretch` frames of the game. Returns the change it ended with, if any.
    std::optional<CompletionPace::Change> Stretch(std::chrono::microseconds waited,
                                                  u32 frames_in_stretch) {
        std::optional<CompletionPace::Change> change;
        for (u32 i = 0; i < CompletionPace::WINDOW; ++i) {
            // The frames are spread over the stretch, the last VBlank taking the rest.
            frames += frames_in_stretch / CompletionPace::WINDOW;
            if (i + 1 == CompletionPace::WINDOW) {
                frames += frames_in_stretch % CompletionPace::WINDOW;
            }
            if (const auto c = pace.NoteVBlank(16ms, waited, frames)) {
                change = c;
            }
        }
        return change;
    }
};

} // namespace

TEST_CASE("Claudhar completion pace shortens only what reaches past the VBlank",
          "[claudhar][pacing]") {
    CompletionPace pace;
    // 10 ms left: a 5 ms delay ends in time, a 9 ms one is within the guard, a 30 ms one is
    // past the VBlank.
    CHECK(pace.Pace(5'000'000, 10'000'000) == 5'000'000);
    CHECK(pace.Pace(9'000'000, 10'000'000) == 10'000'000 - CompletionPace::GUARD_NS);
    CHECK(pace.Pace(30'000'000, 10'000'000) == 10'000'000 - CompletionPace::GUARD_NS);
    // Less than the guard left: told at once. No delay, or no known VBlank: untouched.
    CHECK(pace.Pace(30'000'000, 1'000'000) == 0);
    CHECK(pace.Pace(0, 10'000'000) == 0);
    CHECK(pace.Pace(30'000'000, 0) == 30'000'000);

    const auto shortened = pace.TakeShortened();
    CHECK(shortened.count == 3);
    CHECK(shortened.total_ns == 500'000 + 21'500'000 + 30'000'000);
    CHECK(pace.TakeShortened().count == 0);
}

TEST_CASE("Claudhar completion pace leaves the model alone on a host without room",
          "[claudhar][pacing]") {
    Game game;
    static_cast<void>(game.pace.NoteVBlank(16ms, 0us, 0)); // The first VBlank starts a stretch.
    CHECK_FALSE(game.pace.ModelSetsPace());

    // The limiter waits for half of every VBlank: room, nothing changes.
    CHECK_FALSE(game.Stretch(8000us, 15));
    // One stretch without waiting is not enough; a second in a row is.
    CHECK_FALSE(game.Stretch(0us, 15));
    const auto change = game.Stretch(0us, 15);
    REQUIRE(change);
    CHECK(change->model_sets_pace);
    CHECK(change->work == 1.f);
    CHECK(change->frame_rate == 0.5f);
    CHECK(game.pace.ModelSetsPace());
    // The model's delays pass untouched now.
    CHECK(game.pace.Pace(30'000'000, 10'000'000) == 30'000'000);
    CHECK(game.pace.TakeShortened().count == 0);
}

TEST_CASE("Claudhar completion pace holds completions again when the work leaves room",
          "[claudhar][pacing]") {
    Game game;
    static_cast<void>(game.pace.NoteVBlank(16ms, 0us, 0));
    // Held with room at 15 frames a stretch, long enough for that state to count as settled.
    for (int i = 0; i < 8; ++i) {
        CHECK_FALSE(game.Stretch(8000us, 15));
    }
    // Turbo: no waiting, the model takes over.
    CHECK_FALSE(game.Stretch(0us, 15));
    REQUIRE(game.Stretch(0us, 15));

    // Back at full speed the model costs frames (10 a stretch instead of 15) and the host
    // works for half of the time: at 15 frames that would be 75%, which leaves room.
    CHECK_FALSE(game.Stretch(8000us, 10));
    const auto back = game.Stretch(8000us, 10);
    REQUIRE(back);
    CHECK_FALSE(back->model_sets_pace);

    // With the host working for 70% of the time, 15 frames would take 105%: no room.
    Game busy;
    static_cast<void>(busy.pace.NoteVBlank(16ms, 0us, 0));
    for (int i = 0; i < 8; ++i) {
        static_cast<void>(busy.Stretch(8000us, 15));
    }
    static_cast<void>(busy.Stretch(0us, 15));
    REQUIRE(busy.Stretch(0us, 15));
    for (int i = 0; i < 10; ++i) {
        CHECK_FALSE(busy.Stretch(4800us, 10));
    }
    CHECK(busy.pace.ModelSetsPace());
}

TEST_CASE("Claudhar completion pace guesses the frame rate it never saw", "[claudhar][pacing]") {
    // A game that started under turbo: completions were never held with room.
    Game game;
    static_cast<void>(game.pace.NoteVBlank(16ms, 0us, 0));
    static_cast<void>(game.Stretch(0us, 10));
    REQUIRE(game.Stretch(0us, 10));

    // 10 frames a stretch is a third of a frame a VBlank: exactly a rate games aim for, so
    // the next one up, a half, is what holding may bring. Work of 50% would become 75%.
    CHECK_FALSE(game.Stretch(8000us, 10));
    const auto back = game.Stretch(8000us, 10);
    REQUIRE(back);
    CHECK_FALSE(back->model_sets_pace);

    // At a frame every VBlank there is nothing above to aim for: the work is taken as it is.
    Game full;
    static_cast<void>(full.pace.NoteVBlank(16ms, 0us, 0));
    static_cast<void>(full.Stretch(0us, 30));
    REQUIRE(full.Stretch(0us, 30));
    CHECK_FALSE(full.Stretch(8000us, 30));
    REQUIRE(full.Stretch(8000us, 30));
    CHECK_FALSE(full.pace.ModelSetsPace());
}

TEST_CASE("Claudhar completion pace judges turbo against full speed", "[claudhar][pacing]") {
    // Turbo at 200%: VBlanks of 8 ms, the limiter never waits. Judged by the stretch alone the
    // host always counts as busy; against the 16 ms a VBlank takes at full speed it works half
    // of the time, and a game at 20 frames a second has room for 30 (75%).
    const auto turbo = [](CompletionPace& pace, u64& frames, u32 frames_in_stretch,
                          std::chrono::nanoseconds full) {
        std::optional<CompletionPace::Change> change;
        for (u32 i = 0; i < CompletionPace::WINDOW; ++i) {
            if (i + 1 == CompletionPace::WINDOW) {
                frames +=
                    frames_in_stretch; // Counted at the stretch's end: only the total matters.
            }
            if (const auto c = pace.NoteVBlank(8ms, 0us, frames, full)) {
                change = c;
            }
        }
        return change;
    };
    CompletionPace pace;
    u64 frames = 0;
    static_cast<void>(pace.NoteVBlank(16ms, 0us, 0, 16ms));
    static_cast<void>(turbo(pace, frames, 0, 0ms)); // A loading screen, judged the old way.
    REQUIRE(turbo(pace, frames, 0, 0ms));
    REQUIRE(pace.ModelSetsPace());
    CHECK_FALSE(turbo(pace, frames, 10, 16ms));
    const auto back = turbo(pace, frames, 10, 16ms);
    REQUIRE(back);
    CHECK_FALSE(back->model_sets_pace);

    // Without the full-speed length it stays as before: turbo has no room.
    CompletionPace old;
    u64 old_frames = 0;
    static_cast<void>(old.NoteVBlank(16ms, 0us, 0));
    for (int i = 0; i < 10; ++i) {
        static_cast<void>(turbo(old, old_frames, 10, 0ms));
    }
    CHECK(old.ModelSetsPace());

    // A host that would be busy for 98% of full speed has no room even under turbo.
    CompletionPace busy;
    u64 busy_frames = 0;
    static_cast<void>(busy.NoteVBlank(16ms, 0us, 0, 8160us));
    for (int i = 0; i < 10; ++i) {
        static_cast<void>(turbo(busy, busy_frames, 10, 8160us));
    }
    CHECK(busy.ModelSetsPace());
}

TEST_CASE("Claudhar completion pace counts a stretch at its speed limit as keeping up",
          "[claudhar][pacing]") {
    // VBlanks of 16 ms at a 100% limit, the limiter never waiting (the waiting went into
    // presentation): the emulation kept its pace, so completions stay held.
    CompletionPace pace;
    static_cast<void>(pace.NoteVBlank(16ms, 0us, 0, 16ms, 16ms));
    u64 frames = 0;
    for (u32 i = 0; i < CompletionPace::WINDOW * 10; ++i) {
        CHECK_FALSE(pace.NoteVBlank(16ms, 0us, ++frames, 16ms, 16ms));
    }
    CHECK_FALSE(pace.ModelSetsPace());

    // Behind: VBlanks of 18 ms against 16 at the limit. The model takes over.
    std::optional<CompletionPace::Change> change;
    for (u32 i = 0; i < CompletionPace::WINDOW * 2; ++i) {
        if (const auto c = pace.NoteVBlank(18ms, 0us, ++frames, 16ms, 16ms)) {
            change = c;
        }
    }
    REQUIRE(change);
    CHECK(change->model_sets_pace);
}

TEST_CASE("Claudhar completion pace waits longer after a return that failed",
          "[claudhar][pacing]") {
    Game game;
    static_cast<void>(game.pace.NoteVBlank(16ms, 0us, 0));
    static_cast<void>(game.Stretch(0us, 10));
    REQUIRE(game.Stretch(0us, 10));
    // Room under the model: held again after two stretches.
    static_cast<void>(game.Stretch(8000us, 10));
    REQUIRE(game.Stretch(8000us, 10));
    // Held, the host does not keep up: back to the model within two stretches.
    static_cast<void>(game.Stretch(0us, 15));
    REQUIRE(game.Stretch(0us, 15));
    CHECK(game.pace.ModelSetsPace());
    // A return now takes four stretches in a row, and more room than the one that failed
    // was tried from (see the next test). The rate with completions held is still unknown
    // (they were never held with room), so it is guessed again.
    for (int i = 0; i < 3; ++i) {
        CHECK_FALSE(game.Stretch(10000us, 10));
    }
    REQUIRE(game.Stretch(10000us, 10));
    CHECK_FALSE(game.pace.ModelSetsPace());
}

TEST_CASE("Claudhar completion pace asks for more room after a return that failed",
          "[claudhar][pacing]") {
    // 16 ms VBlanks: waiting 4 ms is 75% of work, 6 ms is 62.5%, 8 ms is 50%.
    Game game;
    static_cast<void>(game.pace.NoteVBlank(16ms, 0us, 0));
    static_cast<void>(game.Stretch(0us, 30));
    REQUIRE(game.Stretch(0us, 30)); // No room: the model sets the pace.
    static_cast<void>(game.Stretch(4000us, 30));
    REQUIRE(game.Stretch(4000us, 30)); // Tried from 75% of work...
    static_cast<void>(game.Stretch(0us, 30));
    REQUIRE(game.Stretch(0us, 30)); // ...and it failed at once.
    REQUIRE(game.pace.ModelSetsPace());
    // The same 75% is not tried again, however long it lasts here (the bar is at 60% and
    // climbs half a point a stretch).
    for (int i = 0; i < 16; ++i) {
        CHECK_FALSE(game.Stretch(4000us, 30));
    }
    // Clearly more room is: 50% of work, after the four stretches the failure asks for.
    std::optional<CompletionPace::Change> back;
    for (int i = 0; i < 4 && !back; ++i) {
        back = game.Stretch(8000us, 30);
    }
    REQUIRE(back);
    CHECK_FALSE(back->model_sets_pace);

    // The bar climbs back: after a failure from 75%, the same work is tried again in time.
    Game later;
    static_cast<void>(later.pace.NoteVBlank(16ms, 0us, 0));
    static_cast<void>(later.Stretch(0us, 30));
    REQUIRE(later.Stretch(0us, 30));
    static_cast<void>(later.Stretch(4000us, 30));
    REQUIRE(later.Stretch(4000us, 30));
    static_cast<void>(later.Stretch(0us, 30));
    REQUIRE(later.Stretch(0us, 30));
    bool again = false;
    for (int i = 0; i < 60 && !again; ++i) {
        again = later.Stretch(4000us, 30).has_value();
    }
    CHECK(again);
}

TEST_CASE("Claudhar completion pace starts a stretch over after a pause", "[claudhar][pacing]") {
    Game game;
    static_cast<void>(game.pace.NoteVBlank(16ms, 0us, 0));
    CHECK_FALSE(game.Stretch(0us, 15));
    // One more stretch without waiting would hand over to the model; a pause in between
    // makes the count start again.
    game.pace.Restart();
    static_cast<void>(game.pace.NoteVBlank(16ms, 0us, game.frames));
    CHECK_FALSE(game.Stretch(0us, 15));
    CHECK(game.Stretch(0us, 15));
}

TEST_CASE("Claudhar screen record counts the game's frames in VBlanks", "[claudhar][pacing]") {
    ScreenRecord record;
    const auto vblank = [&](bool model = false, CompletionPace::Shortened s = {}) {
        record.NoteVBlank(model, s);
    };
    // A frame every second VBlank four times, then one after three VBlanks, then one after
    // five, with the model setting the pace for the last five VBlanks.
    record.NoteGameFrame();
    for (int i = 0; i < 4; ++i) {
        vblank();
        vblank();
        record.NoteGameFrame();
    }
    vblank(false, {2, 3'000'000});
    vblank();
    vblank();
    record.NoteGameFrame();
    for (int i = 0; i < 5; ++i) {
        vblank(true);
    }
    record.NoteGameFrame();

    const std::string text = record.TakeSummary();
    CHECK(text.find("the game's frames 7 in 16 VBlanks (26.2 a second at full speed)") !=
          std::string::npos);
    CHECK(text.find("1 for 0, 2 for 4, 3 for 1, more for 1, at most 5") != std::string::npos);
    CHECK(text.find("main screen 0 (") != std::string::npos);
    CHECK(text.find("second screen") == std::string::npos);
    CHECK(text.find("set the pace for 5 VBlanks; 2 completions told early, by 3.0 ms in all") !=
          std::string::npos);
    // The next interval starts from nothing, but still counts from the last frame.
    vblank();
    record.NoteGameFrame();
    CHECK(record.TakeSummary().find("the game's frames 1 in 1 VBlanks") != std::string::npos);
}

TEST_CASE("Claudhar screen record times each window's presents", "[claudhar][pacing]") {
    ScreenRecord record;
    const ScreenRecord::Clock::time_point start = ScreenRecord::Clock::time_point{} + 1h;
    // Main screen: gaps of 33, 33, 50 and 70 ms. Second screen: one gap of 16 ms.
    record.NotePresent(0, start);
    record.NotePresent(0, start + 33ms);
    record.NotePresent(0, start + 66ms);
    record.NotePresent(0, start + 116ms);
    record.NotePresent(0, start + 186ms);
    record.NotePresent(1, start);
    record.NotePresent(1, start + 16ms);

    std::string text = record.TakeSummary();
    CHECK(text.find("main screen 5 (gaps over 20 ms 4, over 40 ms 2, over 60 ms 1, longest 70 "
                    "ms;") != std::string::npos);
    CHECK(text.find("second screen 2 (gaps over 20 ms 0, over 40 ms 0, over 60 ms 0, longest 16 "
                    "ms;") != std::string::npos);

    // After a pause the next present is not timed from the one before it.
    record.SkipGap();
    record.NotePresent(0, start + 10s);
    record.NotePresent(0, start + 10s + 16ms);
    text = record.TakeSummary();
    CHECK(text.find("main screen 2 (gaps over 20 ms 0, over 40 ms 0, over 60 ms 0, longest 16 "
                    "ms;") != std::string::npos);
}

TEST_CASE("Claudhar screen record sums each window's display calls", "[claudhar][pacing]") {
    ScreenRecord record;
    // Three presents of the main screen: vkQueuePresentKHR took 1, 3 and 9 ms, the wait for
    // an image 0, 0 and 6 ms.
    record.NotePresent(0, ScreenRecord::Clock::time_point{} + 1h);
    record.NoteCalls(0, 0ms, 1ms);
    record.NoteCalls(0, 0ms, 3ms);
    record.NoteCalls(0, 6ms, 9ms);
    record.NotePaced(0, {.paced = 5, .late = 2, .restarts = 1});
    record.NoteUnshown(0, 4);
    record.NoteUnshown(0, 3);
    std::string text = record.TakeSummary();
    CHECK(text.find("vkQueuePresentKHR 4.33 ms each, over 2 ms 2, over 4 ms 1, over 8 ms 1; the "
                    "wait for an image 2.00 ms each, over 4 ms 1; given a display time 5, late "
                    "for it 2, pacing restarted 1; finished but not shown 7)") !=
          std::string::npos);
    // Counted once.
    text = record.TakeSummary();
    CHECK(text.find("vkQueuePresentKHR 0.00 ms each, over 2 ms 0") != std::string::npos);
}

namespace {

constexpr s64 REFRESH_120 = 8'333'333;
constexpr s64 VBLANK = 16'715'112; // 1 s / 59.8261

/// The refreshes from each image's display time to the next, for `images` images that arrive
/// every `interval` nanoseconds of the game's time, each off by the next entry of `jitter`.
std::vector<s64> Steps(DisplayPace& pace, s64 refresh, s64 interval, int images,
                       const std::vector<s64>& jitter, s64 start = 1'000'000'000) {
    std::vector<s64> steps;
    s64 before = 0;
    for (int i = 0; i < images; ++i) {
        const s64 now = start + i * interval + jitter[i % jitter.size()];
        const s64 at = pace.Next(now, refresh, i == 0 ? 0 : interval);
        if (before != 0 && at != 0) {
            // A display time is a whole number of refreshes after the one before.
            CHECK((at - before) % refresh == 0);
            steps.push_back((at - before) / refresh);
        }
        // The first image goes out as it is, without a time to count from.
        before = at;
    }
    return steps;
}

} // namespace

TEST_CASE("Claudhar display pace gives each frame the same refreshes", "[claudhar][pacing]") {
    // A 60 fps game on a 120 Hz display, arrivals up to 3 ms early or late: two refreshes
    // a frame, and three where the 0.28% between 59.83 and 60 comes due (once in about 175).
    DisplayPace pace;
    const std::vector<s64> jitter = {0, 2'500'000, -3'000'000, 1'000'000, -1'500'000, 3'000'000};
    const std::vector<s64> steps = Steps(pace, REFRESH_120, VBLANK, 600, jitter);
    REQUIRE(steps.size() == 598);
    const auto twos = std::count(steps.begin(), steps.end(), 2);
    const auto threes = std::count(steps.begin(), steps.end(), 3);
    CHECK(twos + threes == 598);
    CHECK(threes >= 2);
    CHECK(threes <= 5);
    const DisplayPace::Counts counts = pace.TakeCounts();
    CHECK(counts.restarts == 1);
    CHECK(counts.late == 0);
    CHECK(counts.paced == 599);
}

TEST_CASE("Claudhar display pace follows the game's frame rate", "[claudhar][pacing]") {
    // A 30 fps game, an image every two VBlanks: four refreshes at 120 Hz, two at 60 Hz.
    DisplayPace at_120;
    for (const s64 step : Steps(at_120, REFRESH_120, 2 * VBLANK, 100, {0, 2'000'000})) {
        CHECK((step == 4 || step == 5));
    }
    DisplayPace at_60;
    const std::vector<s64> steps = Steps(at_60, 2 * REFRESH_120, 2 * VBLANK, 100, {0});
    CHECK(std::count(steps.begin(), steps.end(), 2) >= 97);
    // On a 90 Hz display a 60 fps game alternates between one and two refreshes.
    DisplayPace at_90;
    const std::vector<s64> uneven = Steps(at_90, 11'111'111, VBLANK, 100, {0});
    CHECK(std::count(uneven.begin(), uneven.end(), 1) >= 45);
    CHECK(std::count(uneven.begin(), uneven.end(), 2) >= 45);
    // At a speed limit of 50% the caller passes twice the game's time: four refreshes.
    DisplayPace half;
    for (const s64 step : Steps(half, REFRESH_120, 2 * VBLANK, 50, {0})) {
        CHECK((step == 4 || step == 5));
    }
}

TEST_CASE("Claudhar display pace recovers from stalls and pauses", "[claudhar][pacing]") {
    DisplayPace pace;
    s64 now = 1'000'000'000;
    CHECK(pace.Next(now, REFRESH_120, 0) == 0);
    for (int i = 0; i < 50; ++i) {
        now += VBLANK;
        CHECK(pace.Next(now, REFRESH_120, VBLANK) > now);
    }
    static_cast<void>(pace.TakeCounts());

    // A 12 ms stall the limiter does not make up for: every later arrival is 12 ms late.
    // The images right after it miss their times; within a second they are ahead again.
    now += 12'000'000;
    int late = 0;
    for (int i = 0; i < 120; ++i) {
        now += VBLANK;
        const s64 at = pace.Next(now, REFRESH_120, VBLANK);
        late += at <= now;
        if (i >= 60) {
            CHECK(at > now);
        }
    }
    CHECK(late > 0);
    CHECK(pace.TakeCounts().restarts == 0);

    // A stall of several refreshes starts the pacing again from the image at hand.
    now += 60'000'000 + VBLANK;
    CHECK(pace.Next(now, REFRESH_120, VBLANK) == 0);
    CHECK(pace.TakeCounts().restarts == 1);

    // So does a pause (a long time between two images), and Reset.
    now += 2'000'000'000;
    CHECK(pace.Next(now, REFRESH_120, 2'000'000'000) == 0);
    now += VBLANK;
    CHECK(pace.Next(now, REFRESH_120, VBLANK) > now);
    pace.Reset();
    now += VBLANK;
    CHECK(pace.Next(now, REFRESH_120, VBLANK) == 0);

    // Without a refresh time there is nothing to count in.
    DisplayPace unknown;
    CHECK(unknown.Next(now, 0, VBLANK) == 0);
}
