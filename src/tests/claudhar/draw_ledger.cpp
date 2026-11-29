// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests what the draw ledger says about background builds and marked moments, with made-up
// times, so that it is checked without a device: a kind of build reports the builds that
// finished since it was last asked, their time split into waiting for shader modules and
// the rest, and the longest build and queue wait; a task wrapped for timing is counted when
// a pool's thread runs it; the builds line counts the ubershader draws of the frames over
// 50 ms and of the whole interval; a mark asked for on another thread is taken once; a
// ledger's first frame drops the mark request and the present times left before it; and
// builder threads that finish builds while the figures are taken lose and double nothing.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/diagnostics/frame_profile.h"
#include "claudhar/shading/draw_ledger.h"
#include "common/thread_worker.h"

using namespace std::chrono_literals;
using Claudhar::Shading::BuildTimes;
using Claudhar::Shading::DrawLedger;

namespace {

/// A moment to count from; any will do, only differences are taken.
const BuildTimes::Clock::time_point START = BuildTimes::Clock::time_point{} + 1h;

/// What the builds line says of a kind of pipeline of which none finished.
const std::string NO_PIPELINES = "0 built in 0.0 ms of builder time, of that 0.0 waiting for "
                                 "shader modules, the longest 0.0 ms, the longest wait in the "
                                 "queue 0.0 ms";

} // namespace

TEST_CASE("A kind of build reports what finished since it was last taken", "[claudhar][log]") {
    BuildTimes builds;
    for (int i = 0; i < 3; ++i) {
        (void)builds.Queue();
    }
    CHECK(builds.Unfinished() == 3u);

    // Taken after 40 ms in the queue; 60 ms waiting for its shader modules, 200 ms more.
    builds.Finish(START, START + 40ms, START + 100ms, START + 300ms);
    // Taken after 490 ms in the queue; its shader modules were ready, 20 ms.
    builds.Finish(START + 10ms, START + 500ms, START + 500ms, START + 520ms);
    CHECK(builds.Unfinished() == 1u);

    BuildTimes::Finished finished = builds.Take();
    CHECK(finished.builds == 2u);
    CHECK(finished.total == 280ms);
    CHECK(finished.for_shaders == 60ms);
    CHECK(finished.longest == 260ms);
    CHECK(finished.longest_queued == 490ms);

    // Taking starts the figures again; the build still queued stays counted.
    finished = builds.Take();
    CHECK(finished.builds == 0u);
    CHECK(finished.total == 0ms);
    CHECK(finished.for_shaders == 0ms);
    CHECK(finished.longest == 0ms);
    CHECK(finished.longest_queued == 0ms);
    CHECK(builds.Unfinished() == 1u);
}

TEST_CASE("A task wrapped for timing is counted when a pool runs it", "[claudhar][log]") {
    BuildTimes builds;
    std::atomic<int> ran{0};
    {
        // The pool that the renderer's shader modules are queued on, with the same call.
        Common::ThreadWorker workers{2, "Test builders"};
        for (int i = 0; i < 100; ++i) {
            workers.QueueWork(builds.Timed([&ran] { ++ran; }));
        }
        workers.WaitForRequests();
    }
    CHECK(ran == 100);
    CHECK(builds.Unfinished() == 0u);
    const BuildTimes::Finished finished = builds.Take();
    CHECK(finished.builds == 100u);
    CHECK(finished.for_shaders == 0ms);
    CHECK(finished.longest <= finished.total);

    // A wrapped task that is never run, as one dropped at shutdown, stays unfinished.
    (void)builds.Timed([&ran] { ++ran; });
    CHECK(builds.Unfinished() == 1u);
    CHECK(builds.Take().builds == 0u);
    CHECK(ran == 100);
}

TEST_CASE("The builds line counts the ubershader's draws in long frames", "[claudhar][log]") {
    DrawLedger ledger;
    auto now = START;
    // One frame, `time` after the frame before, with draws of three of the four outcomes.
    const auto frame = [&](BuildTimes::Clock::duration time, u32 specialized, u32 ubershader_gpu,
                           u32 ubershader_cpu) {
        now += time;
        ledger.requested += specialized + ubershader_gpu + ubershader_cpu;
        ledger.specialized_gpu_vertices += specialized;
        ledger.ubershader_gpu_vertices += ubershader_gpu;
        ledger.ubershader_cpu_vertices += ubershader_cpu;
        ledger.CountFrame(now);
    };

    // The first frame starts the timings. Its draws are the interval's, in no timed frame.
    frame(0ms, 1, 1, 0);
    frame(10ms, 5, 0, 0);
    frame(80ms, 2, 4, 1); // Over 50 ms.
    frame(51ms, 0, 3, 0); // Over 50 ms.
    frame(50ms, 4, 2, 0); // Not over 50 ms.
    // A frame that spans a pause is no hitch, however long: its draws are only the interval's.
    Claudhar::Shading::MarkEmulationPaused();
    frame(5s, 0, 9, 0);

    // Two specialized pipelines, no GPU-vertex ubershader pipeline and one shader module
    // finished in the interval.
    for (int i = 0; i < 3; ++i) {
        (void)ledger.building.Queue();
    }
    ledger.building.Finish(START, START + 40ms, START + 100ms, START + 300ms);
    ledger.building.Finish(START + 10ms, START + 500ms, START + 500ms, START + 520ms);
    (void)ledger.building_shaders.Queue();
    ledger.building_shaders.Finish(START, START + 200us, START + 200us, START + 3700us);

    // The shading line still counts the builds queued and not finished, as it always did.
    CHECK(ledger.Summary() ==
          "requested 32, drawn 32 (specialized GPU-vertex 12, specialized CPU-vertex 0, "
          "ubershader GPU-vertex 19, ubershader CPU-vertex 1), empty 0, invalid 0, CPU-vertex "
          "fallbacks 0, building: specialized 1, GPU-vertex ubershader 0, compile_waits 0, "
          "skipped 0");

    CHECK(ledger.TakeBuildsSummary() ==
          "specialized pipelines: 2 built in 280.0 ms of builder time, of that 60.0 waiting "
          "for shader modules, the longest 260.0 ms, the longest wait in the queue 490.0 ms; "
          "GPU-vertex ubershader pipelines: " +
              NO_PIPELINES +
              "; shader modules: 1 built in 3.5 ms of builder time, the longest 3.5 ms, the "
              "longest wait in the queue 0.2 ms; frames over 50 ms: 2 lasting 131 ms with 10 "
              "draws, of them ubershader GPU-vertex 7 and ubershader CPU-vertex 1; the whole "
              "interval: 32 draws, of them ubershader GPU-vertex 19 and ubershader CPU-vertex 1");

    // The build figures were taken; the frames' figures stay until the interval's lines are
    // written, which starts them again.
    const std::string no_builds = "specialized pipelines: " + NO_PIPELINES +
                                  "; GPU-vertex ubershader pipelines: " + NO_PIPELINES +
                                  "; shader modules: 0 built in 0.0 ms of builder time, the "
                                  "longest 0.0 ms, the longest wait in the queue 0.0 ms; ";
    CHECK(ledger.TakeBuildsSummary() ==
          no_builds +
              "frames over 50 ms: 2 lasting 131 ms with 10 draws, of them ubershader GPU-vertex "
              "7 and ubershader CPU-vertex 1; the whole interval: 32 draws, of them ubershader "
              "GPU-vertex 19 and ubershader CPU-vertex 1");
    REQUIRE(ledger.LogPeriodically(0s, now));
    frame(60ms, 1, 0, 2);
    CHECK(ledger.TakeBuildsSummary() ==
          no_builds +
              "frames over 50 ms: 1 lasting 60 ms with 3 draws, of them ubershader GPU-vertex 0 "
              "and ubershader CPU-vertex 2; the whole interval: 3 draws, of them ubershader "
              "GPU-vertex 0 and ubershader CPU-vertex 2");
    CHECK(ledger.Skipped() == 0);
    Claudhar::Diagnostics::Profile().Reset();
}

TEST_CASE("A mark asked for on another thread is taken once", "[claudhar][log]") {
    using Claudhar::Shading::RequestMark;
    using Claudhar::Shading::TakeMarkRequest;
    CHECK_FALSE(TakeMarkRequest());

    // Two requests before the emulation thread's next frame share one line.
    std::thread asking{[] {
        RequestMark();
        RequestMark();
    }};
    asking.join();
    CHECK(TakeMarkRequest());
    CHECK_FALSE(TakeMarkRequest());

    // The line says how far into the interval the moment is, then the counters as they stand.
    DrawLedger ledger;
    auto now = START;
    ledger.CountFrame(now);
    for (int i = 0; i < 4; ++i) {
        now += 55ms;
        ledger.requested += 3;
        ledger.specialized_gpu_vertices += 2;
        ++ledger.ubershader_gpu_vertices;
        ledger.CountFrame(now);
    }
    CHECK(ledger.MarkSummary() == "0.2 s and 4 frames into the interval; " + ledger.Summary());
    CHECK(ledger.MarkSummary().ends_with(
        "requested 12, drawn 12 (specialized GPU-vertex 8, specialized CPU-vertex 0, ubershader "
        "GPU-vertex 4, ubershader CPU-vertex 0), empty 0, invalid 0, CPU-vertex fallbacks 0, "
        "building: specialized 0, GPU-vertex ubershader 0, compile_waits 0, skipped 0"));

    // The ledger's once-per-frame call takes a request, whether or not its own lines are due.
    RequestMark();
    CHECK_FALSE(ledger.LogPeriodically(10s, now));
    CHECK_FALSE(TakeMarkRequest());
    Claudhar::Diagnostics::Profile().Reset();
}

TEST_CASE("A ledger's first frame drops what was left before it", "[claudhar][log]") {
    using Claudhar::Shading::RequestMark;
    using Claudhar::Shading::TakeMarkRequest;
    // What a loading screen, or a game closed while paused, leaves in the process: a mark
    // request that no frame took, and the present threads' longest times after the last line.
    auto& presents = Claudhar::Diagnostics::Presents();
    RequestMark();
    presents.NoteLockHeld(120ms);
    presents.NoteAcquire(750ms);
    DrawLedger ledger;
    ledger.CountFrame(START);
    CHECK_FALSE(TakeMarkRequest());
    CHECK(presents.TakeLongestLockHeld() == 0ms);
    CHECK(presents.TakeLongestAcquire() == 0ms);

    // Only the first frame does so: what comes during play is kept for its line.
    RequestMark();
    presents.NoteAcquire(5ms);
    ledger.CountFrame(START + 16ms);
    CHECK(presents.TakeLongestAcquire() == 5ms);
    CHECK(TakeMarkRequest());
    Claudhar::Diagnostics::Profile().Reset();
}

TEST_CASE("Builds that finish while the figures are taken are counted once", "[claudhar][log]") {
    // Four builder threads finish builds of ever longer times while the reader takes the
    // figures. Over all takes, every build and all of its time must be there exactly once,
    // and the longest build and queue wait must come out at their true values.
    constexpr int THREADS = 4;
    constexpr int BUILDS = 50000;
    BuildTimes builds;
    for (int i = 0; i < THREADS * BUILDS; ++i) {
        (void)builds.Queue();
    }
    std::atomic<bool> go{false};
    std::vector<std::thread> builders;
    for (int thread = 0; thread < THREADS; ++thread) {
        builders.emplace_back([&builds, &go, thread] {
            while (!go.load()) {
            }
            for (int i = 1; i <= BUILDS; ++i) {
                // Queued for i ns, waiting for shader modules for 1 ns, building for
                // 4 * i + thread ns in all.
                const auto taken = START + std::chrono::nanoseconds{i};
                builds.Finish(START, taken, taken + 1ns,
                              taken + std::chrono::nanoseconds{4 * i + thread});
            }
        });
    }
    go.store(true);
    BuildTimes::Finished sum;
    const auto take = [&] {
        const BuildTimes::Finished taken = builds.Take();
        sum.builds += taken.builds;
        sum.total += taken.total;
        sum.for_shaders += taken.for_shaders;
        sum.longest = std::max(sum.longest, taken.longest);
        sum.longest_queued = std::max(sum.longest_queued, taken.longest_queued);
    };
    for (int i = 0; i < 20000; ++i) {
        take();
    }
    for (std::thread& builder : builders) {
        builder.join();
    }
    take();

    // Each thread's builds take 4 * (1 + ... + BUILDS) + BUILDS * thread ns.
    const s64 series = static_cast<s64>(BUILDS) * (BUILDS + 1) / 2;
    const s64 total = THREADS * 4 * series + static_cast<s64>(BUILDS) * (0 + 1 + 2 + 3);
    CHECK(sum.builds == static_cast<u32>(THREADS * BUILDS));
    CHECK(sum.total == std::chrono::nanoseconds{total});
    CHECK(sum.for_shaders == std::chrono::nanoseconds{THREADS * BUILDS});
    CHECK(sum.longest == std::chrono::nanoseconds{4 * BUILDS + THREADS - 1});
    CHECK(sum.longest_queued == std::chrono::nanoseconds{BUILDS});
    CHECK(builds.Unfinished() == 0u);
    CHECK(builds.Take().builds == 0u);
}
