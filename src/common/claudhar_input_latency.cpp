// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Claudhar: the press-to-screen timing described in claudhar_input_latency.h. One press is
// followed at a time through atomics; the samples and the log line are kept by the present
// thread, the only one that ends a press.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include "common/claudhar_input_latency.h"
#include "common/logging/log.h"

namespace Common::InputLatency {
namespace {

/// Presses summarized in one log line: about a minute of play with a button every few seconds
constexpr std::size_t SAMPLES = 16;
/// A press followed for longer than this is let go: no display takes a second for an image
constexpr u64 STALE_NS = 1'000'000'000;

u64 NowNs() {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count());
}

/// One followed press at a time of one kind of input
struct Tracker {
    // The press followed: when the game got it (0 while none is followed), the image awaited for
    // it (0 until one is queued), when that image was queued and when it was handed to the display
    std::atomic<u64> press_ns{};
    std::atomic<u32> awaited_id{};
    std::atomic<u64> composed_ns{};
    std::atomic<u64> handed_ns{};

    // Of the window's present thread: the presses ended since the last log line, in milliseconds
    std::array<double, SAMPLES> to_image_ms{};
    std::array<double, SAMPLES> to_display_ms{};
    std::size_t count{};
    bool shown_times{};
};

std::array<Tracker, 2> trackers;

Tracker& Of(Input input) {
    return trackers[static_cast<std::size_t>(input)];
}

/// Present thread: one press ended, the display having had the image at `display_ns`
/// (`reported`: by its own report, otherwise when it was handed over). Logs every SAMPLES.
void End(Input input, u64 display_ns, bool reported) {
    auto& [press_ns, awaited_id, composed_ns, handed_ns, to_image_ms, to_display_ms, count,
           shown_times] = Of(input);
    const u64 start = press_ns.load(std::memory_order_acquire);
    const u64 composed = composed_ns.load(std::memory_order_relaxed);
    if (start != 0 && composed >= start && display_ns >= composed) {
        to_image_ms[count] = static_cast<double>(composed - start) / 1e6;
        to_display_ms[count] = static_cast<double>(display_ns - start) / 1e6;
        shown_times = reported;
        count++;
    }
    awaited_id.store(0, std::memory_order_relaxed);
    press_ns.store(0, std::memory_order_release);
    if (count < SAMPLES) {
        return;
    }
    count = 0;
    const auto middle_and_most = [](std::array<double, SAMPLES> values) {
        std::sort(values.begin(), values.end());
        return std::pair{values[SAMPLES / 2], values[SAMPLES - 1]};
    };
    const auto [image_mid, image_max] = middle_and_most(to_image_ms);
    const auto [display_mid, display_max] = middle_and_most(to_display_ms);
    LOG_INFO(Frontend,
             "Claudhar input, the last {} {}: from the game getting a press to the next image "
             "queued {:.1f} ms (at most {:.1f}), to that image {} {:.1f} ms (at most {:.1f}); the "
             "game's own frames of lag come on top",
             SAMPLES, input == Input::Touch ? "touches" : "presses", image_mid, image_max,
             shown_times ? "shown by the display" : "handed to the display", display_mid,
             display_max);
}

} // Anonymous namespace

void NotePress(Input input) {
    Tracker& t = Of(input);
    // (A press whose image never reached the display, as when the window went away, is let go
    // after a second, so the next can be followed)
    const u64 now = NowNs();
    const u64 followed = t.press_ns.load(std::memory_order_relaxed);
    if (followed != 0 && now - followed < STALE_NS) {
        return;
    }
    t.composed_ns.store(0, std::memory_order_relaxed);
    t.handed_ns.store(0, std::memory_order_relaxed);
    t.awaited_id.store(0, std::memory_order_relaxed);
    t.press_ns.store(now, std::memory_order_release);
}

void NoteComposed(Input input, u32 present_id) {
    Tracker& t = Of(input);
    if (present_id == 0 || t.press_ns.load(std::memory_order_acquire) == 0 ||
        t.awaited_id.load(std::memory_order_relaxed) != 0) {
        return;
    }
    t.composed_ns.store(NowNs(), std::memory_order_relaxed);
    t.awaited_id.store(present_id, std::memory_order_release);
}

void NoteHandedOver(Input input, u32 present_id, bool timed) {
    Tracker& t = Of(input);
    const u32 awaited = t.awaited_id.load(std::memory_order_acquire);
    if (awaited == 0 || present_id != awaited) {
        return;
    }
    const u64 now = NowNs();
    t.handed_ns.store(now, std::memory_order_relaxed);
    if (!timed) {
        End(input, now, false);
    }
}

void NoteShown(u32 present_id, u64 display_time_ns) {
    Tracker& t = Of(Input::Button);
    const u32 awaited = t.awaited_id.load(std::memory_order_acquire);
    if (awaited == 0 || static_cast<s32>(present_id - awaited) < 0) {
        return;
    }
    const u64 handed = t.handed_ns.load(std::memory_order_relaxed);
    if (present_id == awaited) {
        End(Input::Button, display_time_ns, true);
    } else if (handed != 0) {
        // (Replaced before it was shown, as in mailbox mode)
        End(Input::Button, handed, false);
    }
}

} // namespace Common::InputLatency
