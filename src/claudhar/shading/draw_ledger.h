// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The draw ledger: counters that show, in every log, that the premier rules held. Each
// draw the renderer is asked for is counted once as requested and once by its outcome
// (drawn by one of the four pipeline kinds, empty or invalid). Skipped draws are the
// requests with no outcome, so a code path that drops a draw without saying so shows up
// there; they and compile waits must stay 0. The Vulkan renderer counts on the emulation
// thread and logs a summary every few seconds from TickFrame, so the counters cost a few
// increments per draw and no logging in the draw path.
//
// The ledger also times what can slow the emulation thread down without breaking a rule:
// long frames, shading the vertices of fallback draws on the CPU, and creating pipelines
// from the driver cache. Those timings cover the time since the last log line, leaving out
// time the emulation spent paused. The renderer presents once per 3DS screen refresh, so
// frames per second of emulation time give the emulation speed. The frame profile
// (claudhar/diagnostics/frame_profile.h) is logged after them, for the same frames. The
// ledger is what knows where a frame and a second end, so it tells the profile, which
// keeps what the slowest frame and each second were made of.
//
// Since 0.0.10-alpha the ledger also says, for each interval:
//   - how long the background builds took (BuildTimes, below). A draw uses the ubershader
//     for exactly as long as its specialized pipeline is being built, so how long a cold
//     start stalls is set by these times, and the log did not have them (Luigi's Mansion:
//     Dark Moon at 4x on Turnip: frames of 150-590 ms for as long as builds were pending);
//   - how many of the draws in frames over 50 ms used the ubershader, against all draws in
//     those frames and in the interval, to test whether the long frames are the ubershader's;
//   - on request, a "Claudhar mark:" line with the counters as they stand (RequestMark), so
//     that a moment the player marks, such as a turbo toggle, can be read between two of
//     the regular lines.

#pragma once

#include <atomic>
#include <chrono>
#include <string>
#include <utility>

#include "claudhar/diagnostics/frame_profile.h"
#include "common/common_types.h"

namespace Claudhar::Shading {

/// The background builds of one kind: how many are queued and not finished, and what the
/// ones that finished took. There is one for each pool of builder threads that works during
/// play: specialized pipelines, GPU-vertex ubershader pipelines, and the shader modules that
/// both are made from.
///
/// Threads: the thread that queues a build (the emulation thread, or the one loading a
/// title's caches) calls Queue; the builder thread that runs it calls Finish; the emulation
/// thread calls Take once per log interval and Unfinished for the shading line. Every value
/// is one atomic, written with fetch_add or RaiseLongest and taken with an exchange that puts
/// zero back, in relaxed order since nothing else depends on them. The values are taken one
/// after another, so a build that finishes at that very moment can have its count in one
/// interval and its time in the next; over a session nothing is lost or counted twice. A
/// build costs the queueing thread one clock read and its builder thread two, or three when
/// it had to wait for a shader module.
class BuildTimes {
public:
    using Clock = std::chrono::steady_clock;

    /// The builds that finished between two calls of Take.
    struct Finished {
        u32 builds = 0;
        Clock::duration total{};          ///< Builder threads' time, from taking to finishing.
        Clock::duration for_shaders{};    ///< Of that, waiting for the builds' shader modules.
        Clock::duration longest{};        ///< The longest single build.
        Clock::duration longest_queued{}; ///< The longest wait from queueing to being taken.
    };

    /// A build is being queued: counts it as unfinished and returns the moment, which the
    /// build gives back to Finish. Called by the queueing thread.
    [[nodiscard]] Clock::time_point Queue() {
        unfinished.fetch_add(1, std::memory_order_relaxed);
        return Clock::now();
    }

    /// A build ended. It was queued at `queued`, a builder thread took it at `taken`, had
    /// everything it waits for at `ready` (the same as `taken` for a build that waits for
    /// nothing) and finished at `done`. Called by that builder thread.
    void Finish(Clock::time_point queued, Clock::time_point taken, Clock::time_point ready,
                Clock::time_point done) {
        total.fetch_add((done - taken).count(), std::memory_order_relaxed);
        for_shaders.fetch_add((ready - taken).count(), std::memory_order_relaxed);
        Diagnostics::RaiseLongest(longest, done - taken);
        Diagnostics::RaiseLongest(longest_queued, taken - queued);
        finished.fetch_add(1, std::memory_order_relaxed);
        unfinished.fetch_sub(1, std::memory_order_relaxed);
    }

    /// Wraps `work`, a build that waits for nothing, into the task to queue in its place:
    /// counted as queued now, timed on the builder thread that runs it. A task that is
    /// dropped unrun stays counted as unfinished, as a dropped pipeline build does.
    template <typename Work>
    [[nodiscard]] auto Timed(Work&& work) {
        return [this, queued = Queue(), task = std::forward<Work>(work)]() mutable {
            const auto taken = Clock::now();
            task();
            Finish(queued, taken, taken, Clock::now());
        };
    }

    /// Builds queued and not finished. Any thread.
    [[nodiscard]] u32 Unfinished() const {
        return unfinished.load(std::memory_order_relaxed);
    }

    /// The builds that finished since the last call. Emulation thread.
    [[nodiscard]] Finished Take() {
        return Finished{
            .builds = finished.exchange(0, std::memory_order_relaxed),
            .total = Clock::duration{total.exchange(0, std::memory_order_relaxed)},
            .for_shaders = Clock::duration{for_shaders.exchange(0, std::memory_order_relaxed)},
            .longest = Clock::duration{longest.exchange(0, std::memory_order_relaxed)},
            .longest_queued =
                Clock::duration{longest_queued.exchange(0, std::memory_order_relaxed)},
        };
    }

private:
    std::atomic<u32> unfinished{0};
    std::atomic<u32> finished{0};
    std::atomic<Clock::rep> total{0};
    std::atomic<Clock::rep> for_shaders{0};
    std::atomic<Clock::rep> longest{0};
    std::atomic<Clock::rep> longest_queued{0};
};

struct DrawLedger {
    using Clock = std::chrono::steady_clock;

    /// Draws the renderer was asked for: GPU-vertex draws it accepted, and CPU-vertex
    /// batches (including the CPU retry of a GPU-vertex draw it did not accept).
    u64 requested = 0;

    // Outcomes. Every draw lands in exactly one of these.
    u64 specialized_gpu_vertices = 0; ///< Specialized pipeline, vertices shaded on the GPU.
    u64 specialized_cpu_vertices = 0; ///< Specialized pipeline, vertices shaded on the CPU.
    u64 ubershader_gpu_vertices = 0;  ///< Ubershader with the draw's GPU vertex shader.
    u64 ubershader_cpu_vertices = 0;  ///< Ubershader, vertices shaded on the CPU.
    u64 empty = 0;                    ///< Nothing to draw: no render target, or no triangles left.
    u64 invalid = 0; ///< Invalid vertex data; drawn by neither Azahar nor Claudhar.

    // Events, not outcomes.
    u64 cpu_vertex_fallbacks = 0; ///< GPU-vertex draws with no pipeline built yet.
    u64 compile_waits = 0;        ///< Times the emulation thread waited for a compile. Must be 0.

    /// The background builds, queued by the emulation thread and counted by the builder
    /// threads: specialized pipelines, GPU-vertex ubershader pipelines and shader modules.
    BuildTimes building;
    BuildTimes building_ubershaders;
    BuildTimes building_shaders;

    /// Total draws drawn.
    [[nodiscard]] u64 Drawn() const {
        return specialized_gpu_vertices + specialized_cpu_vertices + ubershader_gpu_vertices +
               ubershader_cpu_vertices;
    }

    /// Requested draws with no outcome. Must be 0.
    [[nodiscard]] u64 Skipped() const {
        return requested - Drawn() - empty - invalid;
    }

    /// Adds the time the emulation thread spent shading a fallback draw's vertices.
    void CountCpuVertexTime(Clock::duration time) {
        cpu_vertex_time += time;
    }

    /// Adds one attempt to create a pipeline from the driver cache on the emulation thread,
    /// the time it took and whether it gave a pipeline.
    void CountPipelineCreation(Clock::duration time, bool created);

    /// Marks the end of a frame at `now`: times it, rates the second it completes and has
    /// the frame profile end its frame and, once a second, mark its second. Called once per
    /// frame from TickFrame, on the emulation thread. Only the host test passes a time.
    void CountFrame(Clock::time_point now = Clock::now());

    /// One log line with every counter.
    [[nodiscard]] std::string Summary() const;

    /// Logs the summary and the timings at most every `interval` while draws happen, and
    /// the summary whenever a rule counter (compile waits, skipped) changed. Called once per
    /// frame, between draws, when every request has its outcome. Returns true when it logged
    /// the timings, so the caller can add its own figures for the same interval. Emulation
    /// thread; starts the next interval of the ledger's timings and of the frame profile.
    /// Only the host test passes a time.
    bool LogPeriodically(std::chrono::seconds interval = std::chrono::seconds{10},
                         Clock::time_point now = Clock::now());

    /// One log line with the timings since the last one, ending with what the frame profile
    /// kept of the slowest frame. Public for the host test.
    [[nodiscard]] std::string Timings() const;

    /// The builds line: for each kind of background build those that finished since the last
    /// call, then the draws of the interval's frames over 50 ms and of all its frames, with
    /// how many of them the ubershader drew. Takes the build figures, so they start again.
    /// Emulation thread, once per interval from LogPeriodically; public for the host test.
    [[nodiscard]] std::string TakeBuildsSummary();

    /// The text of a mark line: how far into the interval the ledger is, by the frames'
    /// time, then every counter as in Summary. Emulation thread; public for the host test.
    [[nodiscard]] std::string MarkSummary() const;

private:
    Clock::time_point last_log{};
    u64 logged_drawn = 0;
    u64 logged_ubershader_gpu_vertices = 0; ///< The two ubershader outcomes at the last line.
    u64 logged_ubershader_cpu_vertices = 0;
    u64 logged_rule_breaks = 0;

    // The draw counters as they stood when the frame before ended, so that a frame's draws
    // are three differences taken at its end and a draw costs nothing more.
    u64 frame_drawn = 0;
    u64 frame_ubershader_gpu_vertices = 0;
    u64 frame_ubershader_cpu_vertices = 0;

    // The same counters when the second before ended, and the second's slowest frame, for the
    // live line.
    u64 second_drawn = 0;
    u64 second_ubershader_gpu_vertices = 0;
    u64 second_ubershader_cpu_vertices = 0;
    Clock::duration second_slowest{};

    // Timings since last_log.
    Clock::time_point last_frame{};
    u32 frames = 0;
    Clock::duration frame_time{}; ///< The frames' total: elapsed time without pauses.
    u32 slow_frames = 0;          ///< Frames over 50 ms: a visible hitch.
    // What those frames over 50 ms held: their time and their draws, all and by ubershader.
    Clock::duration slow_frame_time{};
    u64 slow_drawn = 0;
    u64 slow_ubershader_gpu_vertices = 0;
    u64 slow_ubershader_cpu_vertices = 0;
    /// Frames over 20, 33 and 100 ms. Like slow_frames, each count includes the longer ones.
    /// At full speed a frame is 16.7 ms, so over 20 ms is a late frame and over 33 ms one
    /// that took two frames' time.
    u32 frames_over_20 = 0;
    u32 frames_over_33 = 0;
    u32 frames_over_100 = 0;
    Clock::duration slowest_frame{};
    // The current second runs on across a log line, so that every second is rated: reset
    // with the interval, the part of a second at the end of each interval was never rated,
    // about a tenth of play. A second that spans two intervals is rated in the later one.
    u32 second_frames = 0;         ///< Frames in the current second of frame time.
    Clock::duration second_time{}; ///< Frame time since the current second began.
    double slowest_second = 0.0;   ///< Lowest speed of a whole second, 0 before the first.
    Clock::duration cpu_vertex_time{};
    u32 pipeline_creations = 0;
    u32 pipelines_created = 0;       ///< Those that gave a pipeline; the rest found nothing.
    u32 slow_pipeline_creations = 0; ///< Those over 2 ms.
    Clock::duration pipeline_time{};
    Clock::duration slowest_pipeline{};
};

/// Tells the ledger that the emulation was paused, so the frame that spans the pause is
/// left out of the timings. Called by the frontend's emulation thread when it resumes.
void MarkEmulationPaused();

/// Asks for one "Claudhar mark:" log line with the ledger's counters as they stand, for a
/// moment that should be findable in the log, such as a turbo toggle. Any thread, at any
/// time, also while no game runs: it only sets an atomic flag. The emulation thread writes
/// the line at the end of its next frame (DrawLedger::LogPeriodically); requests made
/// before that frame share one line. A request still waiting at a renderer's first frame
/// (made while a game loaded, or left by a game closed while paused) is dropped there.
void RequestMark();

/// Takes the request for a mark: true once after any number of RequestMark calls. Emulation
/// thread, once per frame from DrawLedger::LogPeriodically; declared for the host test.
[[nodiscard]] bool TakeMarkRequest();

} // namespace Claudhar::Shading
