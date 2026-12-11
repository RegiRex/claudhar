// Copyright 2015-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#include <algorithm>
#include "claudhar/diagnostics/frame_profile.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/frontend/emu_window.h"
#include "core/movie.h"
#include "core/tracer/recorder.h"
#include "video_core/debug_utils/debug_utils.h"
#include "video_core/renderer_base.h"

namespace VideoCore {

RendererBase::RendererBase(Core::System& system_, Frontend::EmuWindow& window,
                           Frontend::EmuWindow* secondary_window_)
    : system{system_}, render_window{window}, secondary_window{secondary_window_} {}

RendererBase::~RendererBase() = default;

// Claudhar: the setting is a factor in steps of 0.25 (from Azahar-rf). "Auto" (0) still
// picks a whole factor from the window, as before.
Common::ResolutionScale RendererBase::GetResolutionScaleFactor() {
    const auto graphics_api = Settings::GetWorkingGraphicsAPI();
    if (graphics_api == Settings::GraphicsAPI::Software) {
        // Software renderer always render at native resolution
        return {};
    }

    const float scale_factor = Settings::values.resolution_factor.GetValue();
    return scale_factor != 0.f ? Common::ResolutionScale::Closest(scale_factor)
                               : Common::ResolutionScale::Whole(std::max<u32>(
                                     render_window.GetFramebufferLayout().GetScalingRatio(), 1));
}

void RendererBase::UpdateCurrentFramebufferLayout(bool is_portrait_mode) {
    const auto update_layout = [is_portrait_mode](Frontend::EmuWindow& window) {
        const Layout::FramebufferLayout& layout = window.GetFramebufferLayout();
        window.UpdateCurrentFramebufferLayout(layout.width, layout.height, is_portrait_mode);
    };
    update_layout(render_window);
    if (secondary_window != nullptr) {
        update_layout(*secondary_window);
    }
}

void RendererBase::EndFrame() {
    current_frame++;

    system.perf_stats->EndSystemFrame();

    render_window.PollEvents();

    {
        // Claudhar: the limiter's sleep is time to spare, kept apart in the frame profile.
        const Claudhar::Diagnostics::ScopedPhase phase{Claudhar::Diagnostics::Phase::FrameLimiter};
        system.frame_limiter.DoFrameLimiting(system.CoreTiming().GetGlobalTimeUs());
    }
    // Claudhar: a title that asked for the New 3DS's clock gets what the host manages of it
    // (Core::Timing::GovernProcessorClock). Judged against real time at most: in turbo the
    // clock is not lowered to go faster than real time, which would make the game itself
    // leave frames out; it is lowered only when the host cannot keep real time.
    const Core::Movie::PlayMode movie = system.Movie().GetPlayMode();
    system.CoreTiming().GovernProcessorClock(
        system.frame_limiter.LastIntervalEmulated(), system.frame_limiter.LastIntervalWork(),
        system.frame_limiter.LastIntervalCpu(), std::min(Settings::GetFrameLimit() / 100.0, 1.0),
        movie == Core::Movie::PlayMode::Recording || movie == Core::Movie::PlayMode::Playing);
    system.perf_stats->BeginSystemFrame();
}

bool RendererBase::IsScreenshotPending() const {
    return settings.screenshot_requested;
}

void RendererBase::RequestScreenshot(void* data, std::function<void(bool)> callback,
                                     const Layout::FramebufferLayout& layout) {
    if (settings.screenshot_requested) {
        LOG_ERROR(Render, "A screenshot is already requested or in progress, ignoring the request");
        return;
    }
    settings.screenshot_bits = data;
    settings.screenshot_complete_callback = callback;
    settings.screenshot_framebuffer_layout = layout;
    settings.screenshot_requested = true;
}
} // namespace VideoCore
