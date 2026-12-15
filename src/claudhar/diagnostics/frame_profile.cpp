// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Formats the frame profile; see frame_profile.h. Everything here runs on the emulation
// thread, once per log interval.

#include <algorithm>
#include <utility>
#include <fmt/format.h>

#include "claudhar/diagnostics/frame_profile.h"

namespace Claudhar::Diagnostics {

namespace {
/// A duration in milliseconds, for the log.
double Ms(FrameProfile::Clock::duration time) {
    return std::chrono::duration<double, std::milli>(time).count();
}
} // namespace

FrameProfile& Profile() {
    static FrameProfile profile;
    return profile;
}

PresentTimes& Presents() {
    static PresentTimes times;
    return times;
}

LongestWork& Longest() {
    static LongestWork longest;
    return longest;
}

FrameProfile::Clock::duration FrameProfile::GpuCommands(const Counters& counters) {
    Clock::duration sum{};
    for (std::size_t i = 0; i < GPU_COMMAND_PHASES; ++i) {
        sum += counters.phases[i];
    }
    return sum;
}

FrameProfile::Counters FrameProfile::Between(const Counters& begin, const Counters& end) {
    Counters d = end;
    for (std::size_t i = 0; i < d.phases.size(); ++i) {
        d.phases[i] -= begin.phases[i];
    }
    for (std::size_t i = 0; i < d.waits.size(); ++i) {
        d.waits[i] -= begin.waits[i];
        d.wait_counts[i] -= begin.wait_counts[i];
    }
    d.worker_busy -= begin.worker_busy;
    d.worker_submits -= begin.worker_submits;
    d.worker_lock -= begin.worker_lock;
    d.unfinished_submissions -= begin.unfinished_submissions;
    d.cpu_vertices -= begin.cpu_vertices;
    d.vertex_bytes -= begin.vertex_bytes;
    d.vertex_span -= begin.vertex_span;
    d.render_passes -= begin.render_passes;
    d.same_target_passes -= begin.same_target_passes;
    for (std::size_t i = 0; i < d.pass_ends.size(); ++i) {
        d.pass_ends[i] -= begin.pass_ends[i];
    }
    d.draw_area_changes -= begin.draw_area_changes;
    d.uploads -= begin.uploads;
    d.downloads -= begin.downloads;
    d.download_bytes -= begin.download_bytes;
    d.new_images -= begin.new_images;
    for (std::size_t i = 0; i < d.stream_stalls.size(); ++i) {
        d.stream_stalls[i] -= begin.stream_stalls[i];
    }
    return d;
}

std::string FrameProfile::SecondsSummary() const {
    // The order of the figures is in the line, so that it can be read without the
    // documentation, in few words, since the seconds need the room; it has no colon or
    // semicolon of its own, which separate it from the seconds and the seconds from each
    // other. The figures mean what they mean in the frame line: times are milliseconds per
    // frame, and the guest's is what the phases leave of the second's frame time.
    std::string line =
        "frames, draws, then per frame ms, guest, GPU commands, CPU vertex shading, "
        "presenting, limiter, GPU wait, worker wait, presentation wait, worker busy, unfinished "
        "submissions, passes, draw area changes, vertex KiB:";
    static const Mark start{};
    const Mark* before = &start;
    for (u32 i = 0; i < mark_count; ++i) {
        const Mark& mark = marks[i];
        const Counters d = Between(before->at, mark.at);
        const u32 frames = mark.frames - before->frames;
        const double n = std::max(frames, 1u);
        const auto phase = [&](Phase p) { return Ms(d.phases[static_cast<std::size_t>(p)]); };
        const auto wait = [&](WaitFor w) { return Ms(d.waits[static_cast<std::size_t>(w)]) / n; };
        const double time = Ms(mark.frame_time - before->frame_time);
        const double gpu = Ms(GpuCommands(d));
        const double presenting = phase(Phase::Presenting);
        const double limiter = phase(Phase::FrameLimiter);
        const double guest = std::max(time - gpu - presenting, 0.0);
        line += fmt::format(
            "{} {} {} {:.2f} {:.2f} {:.2f} {:.2f} {:.2f} {:.2f} {:.2f} {:.2f} {:.2f} {:.2f} "
            "{:.1f} {:.1f} {:.0f} {:.0f}",
            i == 0 ? "" : ";", frames, mark.draws - before->draws, time / n, guest / n, gpu / n,
            phase(Phase::CpuVertices) / n, (presenting - limiter) / n, limiter / n,
            wait(WaitFor::Gpu), wait(WaitFor::VulkanWorker), wait(WaitFor::PresentFrame),
            Ms(d.worker_busy) / n, d.unfinished_submissions / n, d.render_passes / n,
            d.draw_area_changes / n, (d.vertex_bytes >> 10) / n);
        before = &mark;
    }
    return line;
}

std::string FrameProfile::SlowestFrameSummary() const {
    const Counters d = Between(slowest.begin, slowest.end);
    const auto phase = [&](Phase p) { return Ms(d.phases[static_cast<std::size_t>(p)]); };
    const auto wait = [&](WaitFor w) { return Ms(d.waits[static_cast<std::size_t>(w)]); };
    // As in the frame line: the guest's time is what the phases leave of the frame, the
    // limiter's sleep is taken out of presenting, and the waits are inside the phases.
    const double gpu = Ms(GpuCommands(d));
    const double presenting = phase(Phase::Presenting);
    const double limiter = phase(Phase::FrameLimiter);
    const double guest = std::max(Ms(slowest.time) - gpu - presenting, 0.0);
    return fmt::format(
        "the slowest frame ended {:.1f} s into the interval: guest CPU and services {:.1f} ms, "
        "GPU commands {:.1f}, presenting {:.1f}, frame limiter {:.1f}; in it waits for the GPU "
        "{:.1f} ms, the Vulkan worker {:.1f}, a free presentation frame {:.1f}, {} texture "
        "uploads and {} new images",
        Ms(slowest.ended) / 1000.0, guest, gpu, presenting - limiter, limiter, wait(WaitFor::Gpu),
        wait(WaitFor::VulkanWorker), wait(WaitFor::PresentFrame), d.uploads, d.new_images);
}

std::string FrameProfile::CommandsSummary(u32 frames) const {
    const double n = std::max(frames, 1u);
    const auto phase = [&](Phase p) { return Ms(now.phases[static_cast<std::size_t>(p)]) / n; };
    return fmt::format(
        "GPU commands per frame: command lists {:.2f} ms, memory fills {:.2f}, display "
        "transfers and texture copies {:.2f}, DMA {:.2f}; vertex data copied for GPU-vertex "
        "draws per frame: {:.0f} KiB, a span of {:.0f} vertices",
        phase(Phase::CommandLists), phase(Phase::MemoryFills), phase(Phase::Transfers),
        phase(Phase::Dma), (now.vertex_bytes >> 10) / n, now.vertex_span / n);
}

std::string FrameProfile::TakeThreadsSummary(u32 frames) const {
    const double n = std::max(frames, 1u);
    const auto longest = [&](WaitFor w) { return Ms(longest_waits[static_cast<std::size_t>(w)]); };
    PresentTimes& presents = Presents();
    // The two times are taken apart, each with one exchange, so they need not come from the
    // same present.
    const double lock_held = Ms(presents.TakeLongestLockHeld());
    const double acquire = Ms(presents.TakeLongestAcquire());
    return fmt::format(
        "the Vulkan worker per frame: busy {:.2f} ms, of that {:.2f} in queue submits and "
        "{:.2f} waiting for the submit lock; submissions the GPU had not finished at the end "
        "of a frame {:.1f}; longest single waits of the emulation thread: for the GPU {:.1f} "
        "ms, the Vulkan worker {:.1f}, a free presentation frame {:.1f}; present threads: "
        "longest hold of the submit lock {:.1f} ms, longest image acquire {:.1f}",
        Ms(now.worker_busy) / n, Ms(now.worker_submits) / n, Ms(now.worker_lock) / n,
        now.unfinished_submissions / n, longest(WaitFor::Gpu), longest(WaitFor::VulkanWorker),
        longest(WaitFor::PresentFrame), lock_held, acquire);
}

std::string LongestWork::TakeSummary() {
    Clock::duration c, cl, cs, ps, pc;
    {
        std::scoped_lock guard{mutex};
        c = std::exchange(chunk, {});
        cl = std::exchange(chunk_lock, {});
        cs = std::exchange(chunk_submit, {});
        ps = std::exchange(present_submit, {});
        pc = std::exchange(present_call, {});
    }
    return fmt::format(
        "the Vulkan worker's longest chunk of commands {:.1f} ms, of that {:.1f} waiting for "
        "the submit lock and {:.1f} in its queue submit; present threads under the submit "
        "lock: longest queue submit {:.1f} ms, longest vkQueuePresentKHR {:.1f}",
        Ms(c), Ms(cl), Ms(cs), Ms(ps), Ms(pc));
}

std::string FrameProfile::StallsSummary() const {
    // In Stream's order.
    static constexpr std::array<const char*, static_cast<std::size_t>(Stream::Count)> names = {
        "vertices and indices",    "uniforms",        "procedural texture tables",
        "lighting and fog tables", "texture uploads", "texture downloads",
        "screen rectangles",
    };
    std::string summary;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (now.stream_stalls[i] != 0) {
            summary +=
                fmt::format("{} {} {}", summary.empty() ? "" : ",", names[i], now.stream_stalls[i]);
        }
    }
    if (summary.empty()) {
        return summary;
    }
    return "waits for the GPU before a part of a stream buffer was used again, by buffer:" +
           summary;
}

std::string FrameProfile::TakeSummary(u32 frames, Clock::duration frame_time) {
    const double n = std::max(frames, 1u);
    const auto phase = [&](Phase p) { return Ms(now.phases[static_cast<std::size_t>(p)]); };
    const auto wait = [&](WaitFor w) { return Ms(now.waits[static_cast<std::size_t>(w)]) / n; };

    // The phases are summed over the same frames as frame_time, so the rest of it is the
    // guest's. A frame left out of frame_time for spanning a pause can make that slightly
    // short, never negative.
    const double gpu = Ms(GpuCommands(now));
    const double presenting = phase(Phase::Presenting);
    const double limiter = phase(Phase::FrameLimiter);
    const double guest = std::max(Ms(frame_time) - gpu - presenting, 0.0);

    // Rare events (waits for the GPU, downloads) are totals: a download every few seconds,
    // each a full wait for the GPU, would round to nothing per frame.
    std::string summary = fmt::format(
        "{:.1f} ms per frame: guest CPU and services {:.1f}, GPU commands {:.1f} (CPU vertex "
        "shading {:.1f} for {:.0f} vertices), presenting {:.1f}, frame limiter {:.1f}; waits "
        "per frame for the GPU {:.2f} ms, the Vulkan worker {:.2f} ms, a free presentation "
        "frame {:.2f} ms; per frame {:.1f} render passes ({:.1f} on the same target as the one "
        "before) and {:.1f} texture uploads; in all {} GPU waits and {} texture downloads "
        "({} KiB)",
        Ms(frame_time) / n, guest / n, gpu / n, phase(Phase::CpuVertices) / n, now.cpu_vertices / n,
        (presenting - limiter) / n, limiter / n, wait(WaitFor::Gpu), wait(WaitFor::VulkanWorker),
        wait(WaitFor::PresentFrame), now.render_passes / n, now.same_target_passes / n,
        now.uploads / n, now.wait_counts[static_cast<std::size_t>(WaitFor::Gpu)], now.downloads,
        now.download_bytes >> 10);

    // What ended the passes, per frame, in PassEnd's order; reasons that never occurred in
    // the interval are left out to keep the line short.
    static constexpr std::array<const char*, static_cast<std::size_t>(PassEnd::Count)> names = {
        "another target",
        "the same image with depth or colour added or dropped",
        "a clear or load change",
        "a copy of a sampled target",
        "clears",
        "texture copies",
        "blits",
        "mipmaps",
        "uploads",
        "downloads",
        "new surfaces",
        "submits",
        "presenting",
    };
    summary += "; passes ended per frame by:";
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (now.pass_ends[i] != 0) {
            summary += fmt::format(" {} {:.1f},", names[i], now.pass_ends[i] / n);
        }
    }
    summary += fmt::format(" draw area changes inside a pass {:.1f}", now.draw_area_changes / n);
    Reset();
    return summary;
}

} // namespace Claudhar::Diagnostics
