// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Formats the frame profile; see frame_profile.h.

#include <algorithm>
#include <fmt/format.h>

#include "claudhar/diagnostics/frame_profile.h"

namespace Claudhar::Diagnostics {

FrameProfile& Profile() {
    static FrameProfile profile;
    return profile;
}

std::string FrameProfile::TakeSummary(u32 frames, Clock::duration frame_time) {
    const auto ms = [](Clock::duration time) {
        return std::chrono::duration<double, std::milli>(time).count();
    };
    const double n = std::max(frames, 1u);
    const auto phase = [&](Phase p) { return ms(phases[static_cast<std::size_t>(p)]); };
    const auto wait = [&](WaitFor w) { return ms(waits[static_cast<std::size_t>(w)]) / n; };

    // The phases are summed over the same frames as frame_time, so the rest of it is the
    // guest's. A frame left out of frame_time for spanning a pause can make that slightly
    // short, never negative.
    const double gpu = phase(Phase::GpuCommands);
    const double presenting = phase(Phase::Presenting);
    const double limiter = phase(Phase::FrameLimiter);
    const double guest = std::max(ms(frame_time) - gpu - presenting, 0.0);

    // Rare events (waits for the GPU, downloads) are totals: a download every few seconds,
    // each a full wait for the GPU, would round to nothing per frame.
    std::string summary = fmt::format(
        "{:.1f} ms per frame: guest CPU and services {:.1f}, GPU commands {:.1f} (CPU vertex "
        "shading {:.1f} for {:.0f} vertices), presenting {:.1f}, frame limiter {:.1f}; waits "
        "per frame for the GPU {:.2f} ms, the Vulkan worker {:.2f} ms, a free presentation "
        "frame {:.2f} ms; per frame {:.1f} render passes ({:.1f} on the same target as the one "
        "before) and {:.1f} texture uploads; in all {} GPU waits and {} texture downloads "
        "({} KiB)",
        ms(frame_time) / n, guest / n, gpu / n, phase(Phase::CpuVertices) / n, cpu_vertices / n,
        (presenting - limiter) / n, limiter / n, wait(WaitFor::Gpu), wait(WaitFor::VulkanWorker),
        wait(WaitFor::PresentFrame), render_passes / n, same_target_passes / n, uploads / n,
        wait_counts[static_cast<std::size_t>(WaitFor::Gpu)], downloads, download_bytes >> 10);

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
        if (pass_ends[i] != 0) {
            summary += fmt::format(" {} {:.1f},", names[i], pass_ends[i] / n);
        }
    }
    summary += fmt::format(" draw area changes inside a pass {:.1f}", draw_area_changes / n);
    Reset();
    return summary;
}

} // namespace Claudhar::Diagnostics
