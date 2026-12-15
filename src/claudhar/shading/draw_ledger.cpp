// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Formats and logs the draw ledger; see draw_ledger.h.

#include <algorithm>
#include <atomic>
#include <fmt/format.h>

#include "claudhar/diagnostics/frame_profile.h"
#include "claudhar/pacing/screen_record.h"
#include "claudhar/shading/draw_ledger.h"
#include "common/logging/log.h"

namespace Claudhar::Shading {

namespace {
/// The 3DS refreshes its screens every 4,481,136 cycles of its 268,111,856 Hz clock.
constexpr double REFRESH_RATE = 268111856.0 / 4481136.0;

/// Set by MarkEmulationPaused, taken by the next CountFrame.
std::atomic<bool> paused{false};

/// Set by RequestMark on any thread, taken by the emulation thread in TakeMarkRequest. The
/// order is relaxed: the flag carries no data, and a request is honoured a frame later at
/// the latest.
std::atomic<bool> mark_requested{false};

/// A duration in milliseconds, for the log.
double Ms(DrawLedger::Clock::duration time) {
    return std::chrono::duration<double, std::milli>(time).count();
}

/// The emulation speed in percent of `frames` presented in `time`.
double Speed(u32 frames, DrawLedger::Clock::duration time) {
    const double seconds = std::chrono::duration<double>(time).count();
    return seconds > 0.0 ? 100.0 * frames / (REFRESH_RATE * seconds) : 0.0;
}
} // namespace

void MarkEmulationPaused() {
    paused.store(true, std::memory_order_relaxed);
}

void RequestMark() {
    mark_requested.store(true, std::memory_order_relaxed);
}

bool TakeMarkRequest() {
    // The load keeps the usual frame, with no request, to one read of the flag.
    return mark_requested.load(std::memory_order_relaxed) &&
           mark_requested.exchange(false, std::memory_order_relaxed);
}

void DrawLedger::CountPipelineCreation(Clock::duration time, bool created) {
    ++pipeline_creations;
    pipelines_created += created;
    slow_pipeline_creations += time > std::chrono::milliseconds{2};
    pipeline_time += time;
    slowest_pipeline = std::max(slowest_pipeline, time);
}

void DrawLedger::CountFrame(Clock::time_point now) {
    auto& profile = Diagnostics::Profile();
    const bool first = last_frame == Clock::time_point{};
    // A frame that spans a pause is not a hitch; leave it out.
    if (!paused.exchange(false, std::memory_order_relaxed) && !first) {
        const auto time = now - last_frame;
        ++frames;
        frame_time += time;
        frames_over_20 += time > std::chrono::milliseconds{20};
        frames_over_33 += time > std::chrono::milliseconds{33};
        slow_frames += time > std::chrono::milliseconds{50};
        frames_over_100 += time > std::chrono::milliseconds{100};
        slowest_frame = std::max(slowest_frame, time);
        if (time > std::chrono::milliseconds{50}) {
            // What a frame that long drew, to test whether the long frames are the ones that
            // draw with the ubershader.
            slow_frame_time += time;
            slow_drawn += Drawn() - frame_drawn;
            slow_ubershader_gpu_vertices += ubershader_gpu_vertices - frame_ubershader_gpu_vertices;
            slow_ubershader_cpu_vertices += ubershader_cpu_vertices - frame_ubershader_cpu_vertices;
        }
        // The profile keeps what the frame was made of if it is the slowest so far.
        profile.EndFrame(now, time, frame_time);
        // The slowest whole second shows a short slowdown that the average hides.
        ++second_frames;
        second_time += time;
        second_slowest = std::max(second_slowest, time);
        if (second_time >= std::chrono::seconds{1}) {
            const double speed = Speed(second_frames, second_time);
            slowest_second = slowest_second == 0.0 ? speed : std::min(slowest_second, speed);
            // Claudhar log line, once a second: what a player watching feels now, for
            // someone following the log live during a device test; the 10-second lines say
            // why afterwards. One line a second, not per frame or draw.
            LOG_INFO(Render_Vulkan,
                     "Claudhar live: {} frames, speed {:.0f}%, slowest frame {:.1f} ms, {} draws, "
                     "{} GPU-vertex and {} CPU-vertex with the ubershader, building {}+{}",
                     second_frames, speed, Ms(second_slowest), Drawn() - second_drawn,
                     ubershader_gpu_vertices - second_ubershader_gpu_vertices,
                     ubershader_cpu_vertices - second_ubershader_cpu_vertices,
                     building.Unfinished(), building_ubershaders.Unfinished());
            second_slowest = {};
            second_drawn = Drawn();
            second_ubershader_gpu_vertices = ubershader_gpu_vertices;
            second_ubershader_cpu_vertices = ubershader_cpu_vertices;
            // The profile keeps where the time went up to here, for the seconds line.
            profile.MarkSecond(frames, frame_time, Drawn() - logged_drawn);
            second_frames = 0;
            second_time = {};
        }
    } else {
        profile.SkipFrame(now);
        // The images presented before and after a pause are not one gap of the game's.
        Pacing::Screen().SkipGap();
        if (first) {
            last_log = now; // The first timings cover the first frames, not the loading.
            profile.Reset();
            // The present threads' longest times belong to the process, not to this ledger:
            // what the game before left in them after its last line is dropped here, so
            // that the first threads line reports this game's presents only.
            static_cast<void>(Diagnostics::Presents().TakeLongestLockHeld());
            static_cast<void>(Diagnostics::Presents().TakeLongestAcquire());
            static_cast<void>(Diagnostics::Longest().TakeSummary());
            // The same for the screen record: its first line is of this game's frames.
            static_cast<void>(Pacing::Screen().TakeSummary());
            // A mark asked for before this renderer's first frame belongs to the loading
            // screen or to the game before (one closed while paused never took it): drop it.
            static_cast<void>(TakeMarkRequest());
        }
    }
    last_frame = now;
    // The next frame's draws are counted from here, whether or not this one was timed.
    frame_drawn = Drawn();
    frame_ubershader_gpu_vertices = ubershader_gpu_vertices;
    frame_ubershader_cpu_vertices = ubershader_cpu_vertices;
}

std::string DrawLedger::Summary() const {
    return fmt::format(
        "requested {}, drawn {} (specialized GPU-vertex {}, specialized CPU-vertex {}, "
        "ubershader GPU-vertex {}, ubershader CPU-vertex {}), empty {}, invalid {}, "
        "CPU-vertex fallbacks {}, building: specialized {}, GPU-vertex ubershader {}, "
        "compile_waits {}, skipped {}",
        requested, Drawn(), specialized_gpu_vertices, specialized_cpu_vertices,
        ubershader_gpu_vertices, ubershader_cpu_vertices, empty, invalid, cpu_vertex_fallbacks,
        building.Unfinished(), building_ubershaders.Unfinished(), compile_waits, Skipped());
}

std::string DrawLedger::Timings() const {
    // The text up to the slowest pipeline lookup is what the log scripts match; what is
    // new is added after it.
    return fmt::format("{} frames in {:.1f} s, speed {:.0f}%, slowest second {:.0f}%; slowest "
                       "frame {:.0f} ms, {} over 50 ms; CPU vertex shading of fallbacks {:.0f} "
                       "ms; pipeline cache lookups on the emulation thread {} ({} found) in "
                       "{:.1f} ms, {} over 2 ms, slowest {:.1f} ms; frames over 20 ms {}, over "
                       "33 ms {}, over 100 ms {}; {}",
                       frames, Ms(frame_time) / 1000.0, Speed(frames, frame_time), slowest_second,
                       Ms(slowest_frame), slow_frames, Ms(cpu_vertex_time), pipeline_creations,
                       pipelines_created, Ms(pipeline_time), slow_pipeline_creations,
                       Ms(slowest_pipeline), frames_over_20, frames_over_33, frames_over_100,
                       Diagnostics::Profile().SlowestFrameSummary());
}

std::string DrawLedger::TakeBuildsSummary() {
    // A pipeline build waits for its shader modules on its builder thread, so its time is
    // given with that part named; a shader module waits for nothing.
    const auto pipelines = [](BuildTimes& builds) {
        const BuildTimes::Finished done = builds.Take();
        return fmt::format("{} built in {:.1f} ms of builder time, of that {:.1f} waiting for "
                           "shader modules, the longest {:.1f} ms, the longest wait in the queue "
                           "{:.1f} ms",
                           done.builds, Ms(done.total), Ms(done.for_shaders), Ms(done.longest),
                           Ms(done.longest_queued));
    };
    const std::string specialized = pipelines(building);
    const std::string ubershaders = pipelines(building_ubershaders);
    const BuildTimes::Finished shaders = building_shaders.Take();
    return fmt::format(
        "specialized pipelines: {}; GPU-vertex ubershader pipelines: {}; shader modules: {} "
        "built in {:.1f} ms of builder time, the longest {:.1f} ms, the longest wait in the "
        "queue {:.1f} ms; frames over 50 ms: {} lasting {:.0f} ms with {} draws, of them "
        "ubershader GPU-vertex {} and ubershader CPU-vertex {}; the whole interval: {} draws, of "
        "them ubershader GPU-vertex {} and ubershader CPU-vertex {}",
        specialized, ubershaders, shaders.builds, Ms(shaders.total), Ms(shaders.longest),
        Ms(shaders.longest_queued), slow_frames, Ms(slow_frame_time), slow_drawn,
        slow_ubershader_gpu_vertices, slow_ubershader_cpu_vertices, Drawn() - logged_drawn,
        ubershader_gpu_vertices - logged_ubershader_gpu_vertices,
        ubershader_cpu_vertices - logged_ubershader_cpu_vertices);
}

std::string DrawLedger::MarkSummary() const {
    return fmt::format("{:.1f} s and {} frames into the interval; {}", Ms(frame_time) / 1000.0,
                       frames, Summary());
}

bool DrawLedger::LogPeriodically(std::chrono::seconds interval, Clock::time_point now) {
    if (TakeMarkRequest()) {
        // Claudhar log line: only when asked for, before the interval's lines when both fall
        // on one frame, so that its place in the interval is the one it reports.
        LOG_INFO(Render_Vulkan, "Claudhar mark: {}", MarkSummary());
    }
    const u64 rule_breaks = compile_waits + Skipped();
    const bool rule_broken = rule_breaks != logged_rule_breaks;
    const bool due = Drawn() != logged_drawn && now - last_log >= interval;
    if (!rule_broken && !due) {
        return false;
    }
    logged_rule_breaks = rule_breaks;
    // Claudhar log line: one per interval at most, plus one when a rule counter changes.
    if (rule_broken) {
        LOG_WARNING(Render_Vulkan, "Claudhar shading: {}", Summary());
    } else {
        LOG_INFO(Render_Vulkan, "Claudhar shading: {}", Summary());
    }
    if (!due) {
        return false;
    }
    // Claudhar log line: the timings of the same interval.
    LOG_INFO(Render_Vulkan, "Claudhar timing: {}", Timings());
    // The frames since the last whole second are marked as a short one, so that the seconds
    // line covers every frame of the interval. The other lines are read before the frame
    // line's summary, which starts the profile's next interval.
    auto& profile = Diagnostics::Profile();
    profile.MarkSecond(frames, frame_time, Drawn() - logged_drawn);
    const std::string seconds = profile.SecondsSummary();
    const std::string commands = profile.CommandsSummary(frames);
    const std::string threads = profile.TakeThreadsSummary(frames);
    const std::string stalls = profile.StallsSummary();
    // Claudhar log line: where those frames' time went.
    LOG_INFO(Render_Vulkan, "Claudhar frame: {}", profile.TakeSummary(frames, frame_time));
    // Claudhar log lines, one each per interval: the same split second by second; the parts
    // of "GPU commands" and the vertex data copied; the renderer's other threads.
    LOG_INFO(Render_Vulkan, "Claudhar seconds: {}", seconds);
    LOG_INFO(Render_Vulkan, "Claudhar commands: {}", commands);
    LOG_INFO(Render_Vulkan, "Claudhar threads: {}", threads);
    // Claudhar log line (0.1.8): the longest single pieces of work on those threads.
    LOG_INFO(Render_Vulkan, "Claudhar longest: {}", Diagnostics::Longest().TakeSummary());
    // Claudhar log line, one per interval: the background builds that finished in it and the
    // ubershader's share of the draws in its long frames.
    LOG_INFO(Render_Vulkan, "Claudhar builds: {}", TakeBuildsSummary());
    // Claudhar log line, one per interval: the frames the game itself made, counted in
    // VBlanks, and the images handed to the display.
    LOG_INFO(Render_Vulkan, "Claudhar screen: {}", Pacing::Screen().TakeSummary());
    if (!stalls.empty()) {
        // Claudhar log line: only in an interval in which a stream buffer stalled.
        LOG_INFO(Render_Vulkan, "Claudhar stream buffers: {}", stalls);
    }
    last_log = now;
    logged_drawn = Drawn();
    logged_ubershader_gpu_vertices = ubershader_gpu_vertices;
    logged_ubershader_cpu_vertices = ubershader_cpu_vertices;
    // second_frames and second_time are kept: the second in progress is rated when it ends.
    frames = slow_frames = frames_over_20 = frames_over_33 = frames_over_100 = pipeline_creations =
        pipelines_created = slow_pipeline_creations = 0;
    slow_drawn = slow_ubershader_gpu_vertices = slow_ubershader_cpu_vertices = 0;
    frame_time = slow_frame_time = slowest_frame = cpu_vertex_time = pipeline_time =
        slowest_pipeline = {};
    slowest_second = 0.0;
    return true;
}

} // namespace Claudhar::Shading
