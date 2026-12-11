// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// See screen_record.h.

#include <algorithm>
#include <utility>
#include <fmt/format.h>
#include "claudhar/pacing/screen_record.h"

namespace Claudhar::Pacing {

namespace {

/// The 3DS's VBlanks a second.
constexpr double VBLANKS_A_SECOND = 59.83;

double Ms(ScreenRecord::Clock::duration time) {
    return std::chrono::duration<double, std::milli>(time).count();
}

} // namespace

void ScreenRecord::NoteVBlank(bool model_sets_pace, CompletionPace::Shortened shortened_) {
    ++vblanks;
    model_vblanks += model_sets_pace;
    ++since_frame;
    shortened.count += shortened_.count;
    shortened.total_ns += shortened_.total_ns;
}

void ScreenRecord::NoteGameFrame() {
    ++game_frames;
    if (had_frame) {
        // Two frames inside one VBlank are counted as one VBlank apart.
        const u32 apart = std::max(since_frame, 1u);
        ++spacing[std::min<u32>(apart, static_cast<u32>(spacing.size())) - 1];
        widest = std::max(widest, apart);
    }
    had_frame = true;
    since_frame = 0;
}

void ScreenRecord::NotePresent(std::size_t window, Clock::time_point now) {
    Presents& p = presents[std::min(window, WINDOWS - 1)];
    const Clock::rep at = now.time_since_epoch().count();
    const Clock::rep last = p.last.exchange(at, std::memory_order_relaxed);
    p.count.fetch_add(1, std::memory_order_relaxed);
    if (last == 0) {
        return;
    }
    const Clock::duration gap{at - last};
    p.over_20.fetch_add(gap > std::chrono::milliseconds{20}, std::memory_order_relaxed);
    p.over_40.fetch_add(gap > std::chrono::milliseconds{40}, std::memory_order_relaxed);
    p.over_60.fetch_add(gap > std::chrono::milliseconds{60}, std::memory_order_relaxed);
    // One writer per window, so a load and a store do for the longest.
    if (gap.count() > p.longest.load(std::memory_order_relaxed)) {
        p.longest.store(gap.count(), std::memory_order_relaxed);
    }
}

void ScreenRecord::SkipGap() {
    for (Presents& p : presents) {
        p.last.store(0, std::memory_order_relaxed);
    }
    had_frame = false;
}

std::string ScreenRecord::TakeSummary() {
    std::string text = fmt::format(
        "the game's frames {} in {} VBlanks ({:.1f} a second at full speed); VBlanks from one "
        "frame to the next: 1 for {}, 2 for {}, 3 for {}, more for {}, at most {}; images "
        "presented:",
        game_frames, vblanks, vblanks ? game_frames * VBLANKS_A_SECOND / vblanks : 0.0, spacing[0],
        spacing[1], spacing[2], spacing[3], widest);
    static constexpr std::array<const char*, WINDOWS> names = {"main screen", "second screen"};
    for (std::size_t i = 0; i < WINDOWS; ++i) {
        Presents& p = presents[i];
        const u32 count = p.count.exchange(0, std::memory_order_relaxed);
        const u32 over_20 = p.over_20.exchange(0, std::memory_order_relaxed);
        const u32 over_40 = p.over_40.exchange(0, std::memory_order_relaxed);
        const u32 over_60 = p.over_60.exchange(0, std::memory_order_relaxed);
        const Clock::duration longest{p.longest.exchange(0, std::memory_order_relaxed)};
        if (i != 0 && count == 0) {
            continue; // No second screen in use.
        }
        text +=
            fmt::format("{} {} {} (gaps over 20 ms {}, over 40 ms {}, over 60 ms {}, "
                        "longest {:.0f} ms)",
                        i == 0 ? "" : ",", names[i], count, over_20, over_40, over_60, Ms(longest));
    }
    text += fmt::format("; the model of the console's GPU time set the pace for {} VBlanks; "
                        "{} completions told early, by {:.1f} ms in all",
                        model_vblanks, shortened.count, shortened.total_ns / 1e6);
    vblanks = model_vblanks = game_frames = widest = 0;
    spacing = {};
    shortened = {};
    return text;
}

ScreenRecord& Screen() {
    static ScreenRecord record;
    return record;
}

} // namespace Claudhar::Pacing
