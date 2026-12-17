// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Claudhar's additions to RF's Vulkan rasterizer, in a file of their own so that RF's files change
// little and each merge of RF stays small (CLAUDE.md, Code). They serve the premier rule: no draw
// is left out and none waits for a compile. RF's stand-in fragment shader draws every draw whose
// own pipeline is not built yet, on every driver (docs/ROADMAP.md, R1). Where the driver cannot
// link a pipeline from parts, as Qualcomm's cannot, PrepareStandIn has every variant of the
// stand-in compiled while the game loads; LogClaudharShading writes the counters that show
// whether the rule held in play.

#include <array>
#include <chrono>
#include "common/logging/log.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_stand_in.h"

namespace Vulkan {

using Pica::Shader::Generator::ProgramType;

// Builds one pipeline of each stand-in variant, with the pass-through vertex shader and a common
// target and state, and waits for them, so that the driver has compiled every variant before
// play. In play a draw needs a pipeline of one variant with its own blending, depth test and
// culling, none of which Qualcomm's driver takes as dynamic state; with the variant compiled once
// the driver makes such a pipeline from what it has (0.1.x measured 112 pipelines of 8 variants
// in 175 ms warm against 1043 to 1620 ms cold on the Thor's driver). The pipelines are kept in
// the stand-in's own driver cache, shared by every title, so this is quick after the first
// session with a driver. Where the driver links pipelines from parts RF's own warm-up does this
// (WarmStandIn), and nothing is done here. Emulation thread, while the game loads, after the
// title's disk cache.
void RasterizerVulkan::PrepareStandIn(const std::atomic_bool& stop_loading,
                                      const VideoCore::DiskResourceLoadCallback& callback) {
    if (!stand_in || stand_in_links_stages) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    // The first session with this driver and this stand-in really compiles every variant: the
    // driver says what it compiled each to, in particular whether a shader spills its registers
    // to scratch memory, for which Qualcomm's driver sets aside 24 MiB a pipeline
    // (docs/analysis/2026-12-09_driver_memory.md on the earlier line)
    const bool first_session = stand_in->DriverCacheWasEmpty();
    if (first_session) {
        WantStandInStatistics((1u << StandIn::NUM_VARIANTS) - 1);
    }

    // What a draw has chosen is put back afterwards
    const PipelineCache::ChosenShader vs = pipeline_cache.ChosenFor(ProgramType::VS);
    const PipelineCache::ChosenShader gs = pipeline_cache.ChosenFor(ProgramType::GS);
    const PipelineCache::ChosenShader fs = pipeline_cache.ChosenFor(ProgramType::FS);
    pipeline_cache.UseTrivialVertexShader(false);
    pipeline_cache.UseTrivialGeometryShader();

    // A target each variant draws to: shadow maps have no attachment, the variants that read the
    // pixel they write have the colour as an input too, and the rest draw to the console's usual
    // colour and depth formats. Shaded at full rate: the driver has no coarse shading.
    std::array<PipelineInfo, StandIn::NUM_VARIANTS> infos{};
    for (u32 variant = 0; variant < StandIn::NUM_VARIANTS; variant++) {
        PipelineInfo& info = infos[variant];
        const bool shadow =
            variant >= STAND_IN_SHADOW_BASE && variant < STAND_IN_OWN_PIXEL_FAST_VARIANT;
        const bool own_pixel = variant == STAND_IN_OWN_PIXEL_FAST_VARIANT ||
                               variant == STAND_IN_OWN_PIXEL_FULL_VARIANT;
        info.state.vertex_layout = software_layout;
        info.state.rasterization.topology.Assign(Pica::PipelineRegs::TriangleTopology::List);
        info.state.blending.color_write_mask = shadow ? 0 : 0xF;
        info.state.blending.logic_op = Pica::FramebufferRegs::LogicOp::Copy;
        info.state.attachments.color =
            shadow ? VideoCore::PixelFormat::Invalid : VideoCore::PixelFormat::RGBA8;
        info.state.attachments.depth =
            shadow ? VideoCore::PixelFormat::Invalid : VideoCore::PixelFormat::D24S8;
        info.state.attachments.sample_count = 1;
        info.state.attachments.color_input = own_pixel ? 1 : 0;
        // Queued on the workers, all at once; one the driver has in its cache is there now
        pipeline_cache.RestoreShader(ProgramType::FS,
                                     {stand_in->ShaderOf(variant), StandIn::IdOf(variant, 0)});
        pipeline_cache.FindPipeline(info, false, false);
    }

    // Then each is waited for, or built here if no worker has begun it
    u32 prepared = 0;
    for (u32 variant = 0; variant < StandIn::NUM_VARIANTS && !stop_loading; variant++) {
        if (callback) {
            callback(VideoCore::LoadCallbackStage::Build, variant, StandIn::NUM_VARIANTS,
                     "Stand-in shader");
        }
        pipeline_cache.RestoreShader(ProgramType::FS,
                                     {stand_in->ShaderOf(variant), StandIn::IdOf(variant, 0)});
        if (GraphicsPipeline* const pipeline =
                pipeline_cache.FindPipeline(infos[variant], true, false)) {
            pipeline->BuildNowOrWait();
            prepared++;
        }
    }
    WantStandInStatistics(0);
    pipeline_cache.RestoreShader(ProgramType::VS, vs);
    pipeline_cache.RestoreShader(ProgramType::GS, gs);
    pipeline_cache.RestoreShader(ProgramType::FS, fs);
    stand_in->StoreDriverCacheWhenGrown();
    LOG_INFO(Render_Vulkan,
             "Claudhar stand-in: {} of {} variants compiled while loading in {} ms ({})", prepared,
             StandIn::NUM_VARIANTS,
             std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now() - start)
                 .count(),
             first_session ? "first session with this driver" : "from the stand-in's cache");
}

// Writes the counters of the premier rule. A compile waited for or a draw left out is a bug
// (CLAUDE.md): the first sixteen frames with one get a warning at once, with the frame they came
// in, and every 600 frames a line sums up the window, if anything happened in it. A compile waited
// for is counted whether it was a pipeline of the stand-in that was still being made or a draw's
// own that the stand-in could not stand in for. Emulation thread, at the end of each frame.
void RasterizerVulkan::LogClaudharShading() {
    if ((claudhar_stand_in_waits != claudhar_warned_stand_in ||
         claudhar_compile_waits != claudhar_warned_own ||
         claudhar_skipped != claudhar_warned_skipped) &&
        claudhar_warned_frames < 16) [[unlikely]] {
        claudhar_warned_frames++;
        LOG_WARNING(Render_Vulkan,
                    "Claudhar shading: frame {}: {} compile waits for the stand-in's pipelines, "
                    "{} for draws' own, {} draws skipped",
                    frame_count, claudhar_stand_in_waits - claudhar_warned_stand_in,
                    claudhar_compile_waits - claudhar_warned_own,
                    claudhar_skipped - claudhar_warned_skipped);
    }
    claudhar_warned_stand_in = claudhar_stand_in_waits;
    claudhar_warned_own = claudhar_compile_waits;
    claudhar_warned_skipped = claudhar_skipped;
    if (frame_count - claudhar_logged_frame < 600) {
        return;
    }
    const u32 waits = claudhar_stand_in_waits + claudhar_compile_waits;
    if ((claudhar_stand_in_draws | waits | claudhar_skipped) != 0) {
        LOG_INFO(Render_Vulkan,
                 "Claudhar shading, frames {} to {}: compile_waits {} ({} for the stand-in's "
                 "pipelines, {} for draws' own), skipped {}; the stand-in drew {} draws",
                 claudhar_logged_frame, frame_count, waits, claudhar_stand_in_waits,
                 claudhar_compile_waits, claudhar_skipped, claudhar_stand_in_draws);
    }
    claudhar_logged_frame = frame_count;
    claudhar_stand_in_waits = 0;
    claudhar_compile_waits = 0;
    claudhar_skipped = 0;
    claudhar_stand_in_draws = 0;
    claudhar_warned_stand_in = 0;
    claudhar_warned_own = 0;
    claudhar_warned_skipped = 0;
}

} // namespace Vulkan
