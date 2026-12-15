// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests the arithmetic behind the log lines of the frame profile and the draw ledger, with
// made-up times, so that it is checked without a device: the frame line keeps its text while
// "GPU commands" is timed in four parts; the seconds line gives each second the difference
// between two marks and its seconds together are the interval; the slowest frame's record
// gets the presenting time on the right side of the frame's end; the ledger rates a second
// that a log line falls into instead of dropping it; and a longest present time is reported
// in exactly one interval when several threads write it.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/diagnostics/frame_profile.h"
#include "claudhar/shading/draw_ledger.h"

using namespace std::chrono_literals;
using Claudhar::Diagnostics::FrameProfile;
using Claudhar::Diagnostics::PassEnd;
using Claudhar::Diagnostics::Phase;
using Claudhar::Diagnostics::Stream;
using Claudhar::Diagnostics::WaitFor;

namespace {

/// The text every seconds line begins with: the order of the figures of each second.
const std::string SECONDS_LEGEND =
    "frames, draws, then per frame ms, guest, GPU commands, CPU vertex shading, presenting, "
    "limiter, GPU wait, worker wait, presentation wait, worker busy, unfinished submissions, "
    "passes, draw area changes, vertex KiB:";

/// A moment to count from; any will do, the profile only takes differences.
const FrameProfile::Clock::time_point START = FrameProfile::Clock::time_point{} + 1h;

} // namespace

TEST_CASE("The frame line keeps its text and the commands line splits it", "[claudhar][log]") {
    FrameProfile profile;
    profile.Add(Phase::CommandLists, 2317ms + 55us);
    profile.Add(Phase::MemoryFills, 301ms);
    profile.Add(Phase::Transfers, 77ms + 400us);
    profile.Add(Phase::Dma, 3ms);
    profile.Add(Phase::CpuVertices, 412ms);
    profile.Add(Phase::Presenting, 1400ms);
    profile.Add(Phase::FrameLimiter, 250ms);
    profile.AddWait(WaitFor::Gpu, 31ms);
    profile.AddWait(WaitFor::Gpu, 7ms);
    profile.AddWait(WaitFor::VulkanWorker, 512ms);
    profile.AddWait(WaitFor::PresentFrame, 12ms);
    for (int i = 0; i < 12345; ++i) {
        profile.CountRenderPass(i % 3 == 0);
    }
    for (int i = 0; i < 5000; ++i) {
        profile.CountPassEnd(PassEnd::OtherTarget);
    }
    for (int i = 0; i < 4000; ++i) {
        profile.CountPassEnd(PassEnd::SameImage);
    }
    for (int i = 0; i < 900; ++i) {
        profile.CountPassEnd(PassEnd::Present);
    }
    for (int i = 0; i < 333; ++i) {
        profile.CountDrawAreaChange();
    }
    for (int i = 0; i < 77; ++i) {
        profile.CountPassEnd(PassEnd::Upload);
        profile.CountUpload();
    }
    profile.CountVertices(123456);
    profile.CountDownload(48 * 1024 + 5);
    // 412 KiB and 9,000 vertices for each of 897 frames.
    profile.CountVertexData(897u * 412 * 1024, 897u * 9000);
    profile.AddWorker(2691ms, 897ms, 89700us);
    profile.AddUnfinishedSubmissions(1794);

    // Four parts that sum to the 3.0 ms of the frame line below.
    CHECK(profile.CommandsSummary(897) ==
          "GPU commands per frame: command lists 2.58 ms, memory fills 0.34, display transfers "
          "and texture copies 0.09, DMA 0.00; vertex data copied for GPU-vertex draws per "
          "frame: 412 KiB, a span of 9000 vertices");

    CHECK(profile.StallsSummary().empty());
    for (int i = 0; i < 3; ++i) {
        profile.CountStreamStall(Stream::Vertices);
    }
    profile.CountStreamStall(Stream::Uploads);
    CHECK(profile.StallsSummary() ==
          "waits for the GPU before a part of a stream buffer was used again, by buffer: "
          "vertices and indices 3, texture uploads 1");

    // The present threads' longest times are taken once: the second summary has none.
    auto& presents = Claudhar::Diagnostics::Presents();
    (void)presents.TakeLongestLockHeld();
    (void)presents.TakeLongestAcquire();
    presents.NoteLockHeld(3ms);
    presents.NoteLockHeld(9ms);
    presents.NoteLockHeld(4ms);
    presents.NoteAcquire(1500us);
    CHECK(profile.TakeThreadsSummary(897) ==
          "the Vulkan worker per frame: busy 3.00 ms, of that 1.00 in queue submits and 0.10 "
          "waiting for the submit lock; submissions the GPU had not finished at the end of a "
          "frame 2.0; longest single waits of the emulation thread: for the GPU 31.0 ms, the "
          "Vulkan worker 512.0, a free presentation frame 12.0; present threads: longest hold "
          "of the submit lock 9.0 ms, longest image acquire 1.5");
    CHECK(profile.TakeThreadsSummary(897).ends_with(
        "longest hold of the submit lock 0.0 ms, longest image acquire 0.0"));

    // The longest work is taken once, and a chunk's split stays with its chunk.
    auto& longest = Claudhar::Diagnostics::Longest();
    (void)longest.TakeSummary();
    longest.NoteChunk(40ms, 30ms, 5ms);
    longest.NoteChunk(300ms, 10ms, 280ms);
    longest.NoteChunk(50ms, 45ms, 1ms);
    longest.NotePresent(2ms, 60ms);
    longest.NotePresent(7ms, 3ms);
    CHECK(longest.TakeSummary() ==
          "the Vulkan worker's longest chunk of commands 300.0 ms, of that 10.0 waiting for "
          "the submit lock and 280.0 in its queue submit; present threads under the submit "
          "lock: longest queue submit 7.0 ms, longest vkQueuePresentKHR 60.0");
    CHECK(longest.TakeSummary().ends_with("longest vkQueuePresentKHR 0.0"));

    // The text the log scripts match, as 0.0.9-alpha with the split of "another target"
    // printed it for the same figures.
    CHECK(profile.TakeSummary(897, 10017ms) ==
          "11.2 ms per frame: guest CPU and services 6.6, GPU commands 3.0 (CPU vertex shading "
          "0.5 for 138 vertices), presenting 1.3, frame limiter 0.3; waits per frame for the "
          "GPU 0.04 ms, the Vulkan worker 0.57 ms, a free presentation frame 0.01 ms; per "
          "frame 13.8 render passes (4.6 on the same target as the one before) and 0.1 texture "
          "uploads; in all 2 GPU waits and 1 texture downloads (48 KiB); passes ended per "
          "frame by: another target 5.6, the same image with depth or colour added or dropped "
          "4.5, uploads 0.1, presenting 1.0, draw area changes inside a pass 0.4");

    // The summary started the next interval.
    CHECK(profile.StallsSummary().empty());
    CHECK(profile.CommandsSummary(1) ==
          "GPU commands per frame: command lists 0.00 ms, memory fills 0.00, display transfers "
          "and texture copies 0.00, DMA 0.00; vertex data copied for GPU-vertex draws per "
          "frame: 0 KiB, a span of 0 vertices");
}

TEST_CASE("The seconds line gives each second its own figures", "[claudhar][log]") {
    FrameProfile profile;
    CHECK(profile.SecondsSummary() == SECONDS_LEGEND);

    // A second of 100 frames of 10 ms with 5,000 draws.
    profile.Add(Phase::CommandLists, 300ms);
    profile.Add(Phase::MemoryFills, 50ms);
    profile.Add(Phase::Transfers, 40ms);
    profile.Add(Phase::Dma, 10ms);
    profile.Add(Phase::CpuVertices, 100ms);
    profile.Add(Phase::Presenting, 200ms);
    profile.Add(Phase::FrameLimiter, 50ms);
    profile.AddWait(WaitFor::Gpu, 10ms);
    profile.AddWait(WaitFor::VulkanWorker, 120ms);
    profile.AddWait(WaitFor::PresentFrame, 5ms);
    profile.AddWorker(250ms, 30ms, 1ms);
    profile.AddUnfinishedSubmissions(150);
    for (int i = 0; i < 350; ++i) {
        profile.CountRenderPass(false);
    }
    for (int i = 0; i < 20000; ++i) {
        profile.CountDrawAreaChange();
    }
    profile.CountVertexData(100u * 412 * 1024, 0);
    profile.MarkSecond(100, 1000ms, 5000);

    // A slower second: 50 frames of 20 ms with 1,000 draws and twice the command lists.
    profile.Add(Phase::CommandLists, 600ms);
    profile.Add(Phase::Presenting, 100ms);
    profile.AddWorker(50ms, 0ms, 0ms);
    profile.AddUnfinishedSubmissions(100);
    for (int i = 0; i < 100; ++i) {
        profile.CountRenderPass(false);
    }
    profile.MarkSecond(150, 2000ms, 6000);

    // The short second that ends the interval: 10 frames in which only the guest ran.
    profile.MarkSecond(160, 2100ms, 6000);
    // No frame since the last mark: nothing to add.
    profile.MarkSecond(160, 2100ms, 6000);

    CHECK(profile.SecondsSummary() ==
          SECONDS_LEGEND +
              " 100 5000 10.00 4.00 4.00 1.00 1.50 0.50 0.10 1.20 0.05 2.50 1.5 3.5 200 412"
              "; 50 1000 20.00 6.00 12.00 0.00 2.00 0.00 0.00 0.00 0.00 1.00 2.0 2.0 0 0"
              "; 10 0 10.00 10.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.0 0.0 0 0");

    // The frame line starts the next interval, with no seconds yet.
    (void)profile.TakeSummary(160, 2100ms);
    CHECK(profile.SecondsSummary() == SECONDS_LEGEND);

    // An interval of more seconds than the table holds: the last entry takes the rest, so
    // the frames of the line are still the frames of the interval.
    for (u32 second = 1; second <= 15; ++second) {
        profile.MarkSecond(second, second * 1000ms, 0);
    }
    const std::string line = profile.SecondsSummary();
    CHECK(std::count(line.begin(), line.end(), ';') == 11);
    CHECK(line.ends_with("; 4 0 1000.00 1000.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.0 "
                         "0.0 0 0"));
}

TEST_CASE("The slowest frame's record has the frame's own time", "[claudhar][log]") {
    FrameProfile profile;

    // An ordinary frame of 10 ms. It is counted 2 ms into presenting it; the other 5 ms of
    // that presenting, 4 of them the limiter's sleep, come after and belong to the next.
    profile.Add(Phase::CommandLists, 3ms);
    profile.BeginPresenting(START);
    profile.EndFrame(START + 2ms, 10ms, 3170ms);
    profile.Add(Phase::FrameLimiter, 4ms);
    profile.EndPresenting(START + 7ms);

    // The slow frame, 40 ms: 7.5 ms of GPU commands with a 2 ms wait for the GPU, and 9 ms
    // of its own presenting before it is counted, most of it the wait for the worker.
    profile.Add(Phase::CommandLists, 6ms);
    profile.Add(Phase::Transfers, 1500us);
    profile.AddWait(WaitFor::Gpu, 2ms);
    for (int i = 0; i < 3; ++i) {
        profile.CountUpload();
    }
    profile.CountNewImage();
    profile.CountNewImage();
    profile.BeginPresenting(START + 30ms);
    profile.AddWait(WaitFor::VulkanWorker, 7ms);
    profile.AddWait(WaitFor::PresentFrame, 1ms);
    profile.EndFrame(START + 39ms, 40ms, 3210ms);
    profile.EndPresenting(START + 40ms);

    // Presenting is 5 + 9 ms with 4 of the limiter; the guest's is the rest of the 40.
    const std::string slowest =
        "the slowest frame ended 3.2 s into the interval: guest CPU and services 18.5 ms, GPU "
        "commands 7.5, presenting 10.0, frame limiter 4.0; in it waits for the GPU 2.0 ms, the "
        "Vulkan worker 7.0, a free presentation frame 1.0, 3 texture uploads and 2 new images";
    CHECK(profile.SlowestFrameSummary() == slowest);

    // A shorter frame after it, and a frame left out of the timings however much happened
    // in it, change nothing.
    profile.Add(Phase::CommandLists, 2ms);
    profile.EndFrame(START + 52ms, 12ms, 3222ms);
    profile.Add(Phase::CommandLists, 900ms);
    profile.SkipFrame(START + 5s);
    CHECK(profile.SlowestFrameSummary() == slowest);

    // Over the interval nothing of presenting is lost or counted twice: 2 + 5 + 9 + 1 ms in
    // three frames, 4 of them the limiter's.
    const std::string frame_line = profile.TakeSummary(3, 62ms);
    CHECK(frame_line.find("presenting 4.3, frame limiter 1.3;") != std::string::npos);

    // An interval that starts inside presenting, as the first does, counts it from there.
    profile.BeginPresenting(START + 6s);
    profile.SkipFrame(START + 6s + 2ms);
    profile.Reset();
    profile.EndPresenting(START + 6s + 5ms);
    CHECK(profile.TakeSummary(1, 10ms).find("presenting 3.0, frame limiter 0.0;") !=
          std::string::npos);
}

TEST_CASE("The ledger rates the second that a log line falls into", "[claudhar][log]") {
    Claudhar::Shading::DrawLedger ledger;
    auto& profile = Claudhar::Diagnostics::Profile();
    auto now = START;
    // One frame with one draw, `time` after the frame before.
    const auto frame = [&](FrameProfile::Clock::duration time) {
        now += time;
        ++ledger.requested;
        ++ledger.specialized_gpu_vertices;
        ledger.CountFrame(now);
    };

    // The first frame starts the timings and is not timed itself. Then frames of 30 ms: a
    // second is 34 of them, 1.02 s, so the seconds end at 1.02, 2.04, ... 9.18 s.
    ledger.CountFrame(now);
    for (int i = 0; i < 330; ++i) {
        frame(30ms);
        REQUIRE_FALSE(ledger.LogPeriodically(10s, now));
    }
    // Two frames of 60 ms end the interval at 10.02 s, in a second that has run for 0.84 s.
    frame(60ms);
    REQUIRE_FALSE(ledger.LogPeriodically(10s, now));
    frame(60ms);

    // 332 frames in 10.02 s; every whole second so far had 34 frames in 1.02 s, 56%.
    const std::string timings = ledger.Timings();
    CHECK(timings.starts_with(
        "332 frames in 10.0 s, speed 55%, slowest second 56%; slowest frame 60 ms, 2 over 50 "
        "ms; CPU vertex shading of fallbacks 0 ms; pipeline cache lookups on the emulation "
        "thread 0 (0 found) in 0.0 ms, 0 over 2 ms, slowest 0.0 ms; frames over 20 ms 332, "
        "over 33 ms 2, over 100 ms 0; the slowest frame ended 10.0 s into the interval: guest "
        "CPU and services 60.0 ms, GPU commands 0.0,"));

    // Nine seconds are marked, each of 34 frames and draws at 30 ms, all of it the guest's.
    const std::string second = " 34 34 30.00 30.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 "
                               "0.0 0.0 0 0";
    std::string seconds = SECONDS_LEGEND + second;
    for (int i = 0; i < 8; ++i) {
        seconds += ";" + second;
    }
    CHECK(profile.SecondsSummary() == seconds);

    // The log line is written and the next interval starts.
    REQUIRE(ledger.LogPeriodically(10s, now));
    CHECK(ledger.Timings().starts_with("0 frames in 0.0 s, speed 0%, slowest second 0%;"));
    CHECK(profile.SecondsSummary() == SECONDS_LEGEND);

    // Six more frames of 30 ms end the second the log line fell into: 26 + 6 frames in
    // 1.02 s, 52%, where a second of the ordinary frames is 56%. It is rated here, in the
    // later interval; until 0.0.10-alpha it was rated nowhere. The seconds line of the new
    // interval begins with the six frames that are its own.
    for (int i = 0; i < 6; ++i) {
        frame(30ms);
    }
    CHECK(ledger.Timings().starts_with("6 frames in 0.2 s, speed 56%, slowest second 52%;"));
    CHECK(profile.SecondsSummary() ==
          SECONDS_LEGEND + " 6 6 30.00 30.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.0 0.0 0 0");
    for (int i = 0; i < 68; ++i) {
        frame(30ms);
    }
    CHECK(ledger.Timings().starts_with("74 frames in 2.2 s, speed 56%, slowest second 52%;"));

    // A frame that spans a pause is in none of the counts.
    Claudhar::Shading::MarkEmulationPaused();
    frame(5s);
    CHECK(ledger.Timings().starts_with("74 frames in 2.2 s, speed 56%, slowest second 52%; "
                                       "slowest frame 30 ms, 0 over 50 ms;"));
    CHECK(ledger.Timings().find("over 33 ms 0, over 100 ms 0;") != std::string::npos);
    CHECK(ledger.Skipped() == 0);
    profile.Reset();
}

TEST_CASE("A longest present time is reported once", "[claudhar][log]") {
    Claudhar::Diagnostics::PresentTimes times;
    times.NoteAcquire(2ms);
    times.NoteAcquire(5ms);
    times.NoteAcquire(3ms);
    CHECK(times.TakeLongestAcquire() == 5ms);
    CHECK(times.TakeLongestAcquire() == 0ms);
    CHECK(times.TakeLongestLockHeld() == 0ms);

    // Two present threads write ever longer times while the reader takes them. Whenever the
    // reader takes, the longest time of all must come out of exactly one take: it is the
    // last each writer writes, so a take that lost it to a writer's stale comparison, or a
    // writer that put back a shorter one over it, would show.
    constexpr int WRITES = 200000;
    std::atomic<bool> go{false};
    const auto writer = [&](int offset) {
        while (!go.load()) {
        }
        for (int i = 1; i <= WRITES; ++i) {
            times.NoteLockHeld(std::chrono::nanoseconds{2 * i + offset});
        }
    };
    std::thread first{writer, 0};
    std::thread second{writer, 1};
    go.store(true);
    FrameProfile::Clock::duration longest{};
    int times_seen = 0;
    const auto take = [&] {
        const auto taken = times.TakeLongestLockHeld();
        times_seen += taken == std::chrono::nanoseconds{2 * WRITES + 1};
        longest = std::max(longest, taken);
    };
    for (int i = 0; i < 20000; ++i) {
        take();
    }
    first.join();
    second.join();
    take();
    CHECK(longest == std::chrono::nanoseconds{2 * WRITES + 1});
    CHECK(times_seen == 1);
    CHECK(times.TakeLongestLockHeld() == 0ms);
}
