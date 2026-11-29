// Copyright 2024-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#include "claudhar/diagnostics/frame_profile.h"
#include "common/assert.h"
#include "video_core/rasterizer_cache/pixel_format.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_render_manager.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_texture_runtime.h"

namespace Vulkan {

constexpr u32 MinDrawsToFlush = 20;

using VideoCore::PixelFormat;
using VideoCore::SurfaceType;

namespace {

/// Claudhar: whether the pass that ends and the one that follows it on another framebuffer
/// draw to one image and differ only in that one of them also has the other attachment: the
/// same colour image with depth added or dropped, or the same depth image with colour added
/// or dropped. The rasterizer gives a draw that neither tests nor writes depth a framebuffer
/// without the depth image, and one that writes no colour a framebuffer without the colour
/// image. Two framebuffers with the same colour image and different depth images are a real
/// change of target, and so is any change to or from a shadow pass, which has no attachments.
/// The blit helper's passes name their one image too, so a draw that goes on with that image
/// and adds the other attachment is counted here as well.
/// Called on the emulation thread when a pass begins, not per draw; reads the two passes.
bool AddsOrDropsAttachment(const RenderPass& ended, const RenderPass& next) {
    if (ended.shadow_rendering || next.shadow_rendering) {
        return false;
    }
    const bool same_color = ended.images[0] && ended.images[0] == next.images[0];
    const bool same_depth = ended.images[1] && ended.images[1] == next.images[1];
    const bool color_changes = !ended.images[0] != !next.images[0];
    const bool depth_changes = !ended.images[1] != !next.images[1];
    return (same_color && depth_changes) || (same_depth && color_changes);
}

} // Anonymous namespace

RenderManager::RenderManager(const Instance& instance, Scheduler& scheduler)
    : instance{instance}, scheduler{scheduler} {}

RenderManager::~RenderManager() = default;

void RenderManager::BeginRendering(const Framebuffer* framebuffer,
                                   Common::Rectangle<u32> draw_rect) {
    // Claudhar: the pass covers the whole framebuffer instead of the draw's rectangle, so a
    // game that moves its viewport between draws no longer ends the pass and begins another
    // for each move. Each draw is still confined to its rectangle by the dynamic scissor the
    // rasterizer sets. On a tiled GPU every pass loads and stores its targets, and Xenoblade
    // Chronicles 3D began 200-500 passes per frame on one target.
    const vk::Rect2D render_area = {
        .offset{.x = 0, .y = 0},
        .extent{
            .width = framebuffer->Width(),
            .height = framebuffer->Height(),
        },
    };
    const RenderPass new_pass = {
        .framebuffer = framebuffer->Handle(),
        .render_pass = framebuffer->RenderPass(),
        .render_area = render_area,
        .clear = {},
        .do_clear = false,
        // Claudhar: carried by the pass for the barrier at its end; see RenderPass.
        .images = framebuffer->Images(),
        .aspects = framebuffer->Aspects(),
        .shadow_rendering = framebuffer->shadow_rendering,
    };
    // Claudhar: counted when the pass goes on with another draw area, which used to end it.
    if (pass == new_pass && draw_rect != last_draw_rect) {
        Claudhar::Diagnostics::Profile().CountDrawAreaChange();
    }
    last_draw_rect = draw_rect;
    BeginRendering(new_pass);
}

void RenderManager::BeginRendering(const RenderPass& new_pass) {
    if (pass == new_pass) [[likely]] {
        num_draws++;
        return;
    }

    // Claudhar: counted for the frame profile. EndRendering keeps the framebuffer of the pass
    // it ended, so this tells a pass that resumes the same target from a new one. A change of
    // framebuffer is counted apart when only the presence of depth or colour changes on one
    // image; `pass` still holds the images of the pass that ends, which is what is compared.
    // The reason is used only when a pass is open.
    const bool same_target = pass.framebuffer == new_pass.framebuffer;
    using Claudhar::Diagnostics::PassEnd;
    PassEnd reason = PassEnd::OtherTarget;
    if (same_target) {
        reason = PassEnd::LoadChange;
    } else if (AddsOrDropsAttachment(pass, new_pass)) {
        reason = PassEnd::SameImage;
    }
    EndRendering(reason);
    Claudhar::Diagnostics::Profile().CountRenderPass(same_target);
    scheduler.Record([info = new_pass](vk::CommandBuffer cmdbuf) {
        const vk::RenderPassBeginInfo renderpass_begin_info = {
            .renderPass = info.render_pass,
            .framebuffer = info.framebuffer,
            .renderArea = info.render_area,
            .clearValueCount = info.do_clear ? 1u : 0u,
            .pClearValues = &info.clear,
        };
        cmdbuf.beginRenderPass(renderpass_begin_info, vk::SubpassContents::eInline);
    });

    pass = new_pass;
}

void RenderManager::EndRendering(Claudhar::Diagnostics::PassEnd reason) {
    if (!pass.render_pass) {
        return;
    }
    Claudhar::Diagnostics::Profile().CountPassEnd(reason); // Claudhar: a pass was open.

    // Claudhar: the barrier is for the images of the pass that ends here. These were members
    // that already held the next framebuffer's images when a draw to another target ended the
    // pass, and were empty when a pass with a single draw followed such a change.
    scheduler.Record([images = pass.images, aspects = pass.aspects,
                      shadow_rendering = pass.shadow_rendering](vk::CommandBuffer cmdbuf) {
        u32 num_barriers = 0;
        vk::PipelineStageFlags pipeline_flags{};
        vk::AccessFlags src_access_flags{};
        std::array<vk::ImageMemoryBarrier, 2> barriers;
        for (u32 i = 0; i < images.size(); i++) {
            if (!images[i]) {
                continue;
            }
            const bool is_color = static_cast<bool>(aspects[i] & vk::ImageAspectFlagBits::eColor);
            if (is_color) {
                pipeline_flags |= shadow_rendering
                                      ? vk::PipelineStageFlagBits::eFragmentShader
                                      : vk::PipelineStageFlagBits::eColorAttachmentOutput;
                src_access_flags = shadow_rendering ? vk::AccessFlagBits::eShaderWrite
                                                    : vk::AccessFlagBits::eColorAttachmentWrite;
            } else {
                pipeline_flags |= vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                  vk::PipelineStageFlagBits::eLateFragmentTests;
                src_access_flags = vk::AccessFlagBits::eDepthStencilAttachmentWrite;
            }
            barriers[num_barriers++] = vk::ImageMemoryBarrier{
                .srcAccessMask = src_access_flags,
                .dstAccessMask =
                    vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eTransferRead,
                .oldLayout = vk::ImageLayout::eGeneral,
                .newLayout = vk::ImageLayout::eGeneral,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = images[i],
                .subresourceRange{
                    .aspectMask = aspects[i],
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = VK_REMAINING_ARRAY_LAYERS,
                },
            };
        }
        cmdbuf.endRenderPass();
        if (num_barriers == 0) {
            return;
        }
        cmdbuf.pipelineBarrier(pipeline_flags,
                               vk::PipelineStageFlagBits::eFragmentShader |
                                   vk::PipelineStageFlagBits::eTransfer,
                               vk::DependencyFlagBits::eByRegion, 0, nullptr, 0, nullptr,
                               num_barriers, barriers.data());
    });

    // Reset state.
    // Claudhar: the rest of the pass is kept. Its framebuffer tells the next pass whether it
    // resumes the same target, and its images are replaced when that pass begins.
    pass.render_pass = VK_NULL_HANDLE;

    // The Mali guide recommends flushing at the end of each major renderpass
    // Testing has shown this has a significant effect on rendering performance
    // Claudhar: not when a submit is what ends the pass. This function is then running
    // inside Scheduler::SubmitExecution, which has already taken its tick; a flush here
    // began a second submit that took the next tick and was sent first, and the outer one
    // followed with an empty command buffer and the earlier tick, so the driver saw the
    // ticks out of order. The submit in progress sends this pass's commands anyway.
    if (num_draws > MinDrawsToFlush && instance.ShouldFlush()) {
        if (reason != Claudhar::Diagnostics::PassEnd::Submit) {
            scheduler.Flush();
        }
        num_draws = 0;
    }
}

vk::RenderPass RenderManager::GetRenderpass(VideoCore::PixelFormat color,
                                            VideoCore::PixelFormat depth, bool is_clear) {
    std::scoped_lock lock{cache_mutex};

    const u32 color_index =
        color == VideoCore::PixelFormat::Invalid ? NumColorFormats : static_cast<u32>(color);
    const u32 depth_index =
        depth == VideoCore::PixelFormat::Invalid
            ? NumDepthFormats
            : (static_cast<u32>(depth - VideoCore::PixelFormat::NumColorFormat));

    ASSERT_MSG(color_index <= NumColorFormats && depth_index <= NumDepthFormats,
               "Invalid color index {} and/or depth_index {}", color_index, depth_index);

    vk::UniqueRenderPass& renderpass = cached_renderpasses[color_index][depth_index][is_clear];
    if (!renderpass) {
        const vk::Format color_format = instance.GetTraits(color).native;
        const vk::Format depth_format = instance.GetTraits(depth).native;
        const vk::AttachmentLoadOp load_op =
            is_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad;
        renderpass = CreateRenderPass(color_format, depth_format, load_op);
    }

    return *renderpass;
}

vk::UniqueRenderPass RenderManager::CreateRenderPass(vk::Format color, vk::Format depth,
                                                     vk::AttachmentLoadOp load_op) const {
    u32 attachment_count = 0;
    std::array<vk::AttachmentDescription, 2> attachments;

    bool use_color = false;
    vk::AttachmentReference color_attachment_ref{};
    bool use_depth = false;
    vk::AttachmentReference depth_attachment_ref{};

    if (color != vk::Format::eUndefined) {
        attachments[attachment_count] = vk::AttachmentDescription{
            .format = color,
            .loadOp = load_op,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
            .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
            .initialLayout = vk::ImageLayout::eGeneral,
            .finalLayout = vk::ImageLayout::eGeneral,
        };

        color_attachment_ref = vk::AttachmentReference{
            .attachment = attachment_count++,
            .layout = vk::ImageLayout::eGeneral,
        };

        use_color = true;
    }

    if (depth != vk::Format::eUndefined) {
        attachments[attachment_count] = vk::AttachmentDescription{
            .format = depth,
            .loadOp = load_op,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .stencilLoadOp = load_op,
            .stencilStoreOp = vk::AttachmentStoreOp::eStore,
            .initialLayout = vk::ImageLayout::eGeneral,
            .finalLayout = vk::ImageLayout::eGeneral,
        };

        depth_attachment_ref = vk::AttachmentReference{
            .attachment = attachment_count++,
            .layout = vk::ImageLayout::eGeneral,
        };

        use_depth = true;
    }

    const vk::SubpassDescription subpass = {
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .inputAttachmentCount = 0,
        .pInputAttachments = nullptr,
        .colorAttachmentCount = use_color ? 1u : 0u,
        .pColorAttachments = &color_attachment_ref,
        .pResolveAttachments = 0,
        .pDepthStencilAttachment = use_depth ? &depth_attachment_ref : nullptr,
    };

    const vk::RenderPassCreateInfo renderpass_info = {
        .attachmentCount = attachment_count,
        .pAttachments = attachments.data(),
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = 0,
        .pDependencies = nullptr,
    };

    return instance.GetDevice().createRenderPassUnique(renderpass_info);
}

} // namespace Vulkan
