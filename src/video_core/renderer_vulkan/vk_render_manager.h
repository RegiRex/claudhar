// Copyright 2024-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <mutex>

#include "claudhar/diagnostics/frame_profile.h"
#include "common/math_util.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace VideoCore {
enum class PixelFormat : u32;
}

namespace Vulkan {

class Instance;
class Scheduler;
class Framebuffer;

struct RenderPass {
    vk::Framebuffer framebuffer;
    vk::RenderPass render_pass;
    vk::Rect2D render_area;
    vk::ClearValue clear;
    u32 do_clear;
    // Claudhar: the images the pass draws to, colour first and depth second, each with its
    // aspect, and whether it draws a shadow map with image stores instead of attachments. They
    // are carried by the pass so that the barrier recorded when it ends names the images it
    // wrote. They used to be members of RenderManager, which BeginRendering set to the next
    // framebuffer's before it ended the open pass, so the barrier named the wrong images.
    // An absent attachment is a null image. operator== leaves these out: while a pass is
    // open its framebuffer handle fixes them, and a pass that has ended never compares equal.
    std::array<vk::Image, 2> images;
    std::array<vk::ImageAspectFlags, 2> aspects;
    bool shadow_rendering;

    bool operator==(const RenderPass& other) const noexcept {
        return std::tie(framebuffer, render_pass, render_area, do_clear) ==
                   std::tie(other.framebuffer, other.render_pass, other.render_area,
                            other.do_clear) &&
               std::memcmp(&clear, &other.clear, sizeof(vk::ClearValue)) == 0;
    }
};

class RenderManager {
    static constexpr u32 NumColorFormats = static_cast<u32>(VideoCore::PixelFormat::NumColorFormat);
    static constexpr u32 NumDepthFormats = static_cast<u32>(VideoCore::PixelFormat::NumDepthFormat);

public:
    explicit RenderManager(const Instance& instance, Scheduler& scheduler);
    ~RenderManager();

    /// Begins a new renderpass with the provided framebuffer as render target.
    void BeginRendering(const Framebuffer* framebuffer, Common::Rectangle<u32> draw_rect);

    /// Begins a new renderpass with the provided render state.
    void BeginRendering(const RenderPass& new_pass);

    /// Exits from any currently active renderpass instance.
    /// Claudhar: the caller says what ends the pass, for the frame profile's counts.
    void EndRendering(Claudhar::Diagnostics::PassEnd reason);

    /// Claudhar: whether a pass is open. A submit ends the open pass through the scheduler's
    /// on-submit hook, and a stream buffer map can submit, so the rasterizer asks after it has
    /// uploaded a draw's indices or vertices and begins the pass again if it ended. Called on
    /// the emulation thread, like BeginRendering and EndRendering; reads the pass.
    [[nodiscard]] bool IsRendering() const noexcept {
        return static_cast<bool>(pass.render_pass);
    }

    /// Returns the renderpass associated with the color-depth format pair
    vk::RenderPass GetRenderpass(VideoCore::PixelFormat color, VideoCore::PixelFormat depth,
                                 bool is_clear);

private:
    /// Creates a renderpass configured appropriately and stores it in cached_renderpasses
    vk::UniqueRenderPass CreateRenderPass(vk::Format color, vk::Format depth,
                                          vk::AttachmentLoadOp load_op) const;

private:
    const Instance& instance;
    Scheduler& scheduler;
    vk::UniqueRenderPass cached_renderpasses[NumColorFormats + 1][NumDepthFormats + 1][2];
    std::mutex cache_mutex;
    /// Claudhar: the open pass, or the last one to end when render_pass is null. Emulation
    /// thread only.
    RenderPass pass{};
    /// Claudhar: the draw area of the last draw, to count changes of it inside a pass.
    Common::Rectangle<u32> last_draw_rect{};
    u32 num_draws{};
};

} // namespace Vulkan
