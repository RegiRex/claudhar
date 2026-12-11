// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <chrono>
#include <deque>
#include <span>
#include <string>
#include "video_core/rasterizer_cache/framebuffer_base.h"
#include "video_core/rasterizer_cache/rasterizer_cache_base.h"
#include "video_core/rasterizer_cache/surface_base.h"
#include "video_core/renderer_vulkan/vk_blit_helper.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_stream_buffer.h"

VK_DEFINE_HANDLE(VmaAllocation)

namespace VideoCore {
struct Material;
}

namespace Vulkan {

class Instance;
class RenderManager;
class Surface;
class DescriptorUpdateQueue;
class RetiredImages; // Claudhar: below, after Handle.

enum Type {
    Current = -1,
    Base = 0,
    Scaled,
    Custom,
    Copy,
    Num,
};

enum ViewType {
    Sample = 0,
    Mip0,
    Storage,
    Depth,
    Stencil,
    Max,
};

struct Handle {
    explicit Handle(const Instance& _instance) : instance(_instance) {}

    ~Handle() {
        Destroy();
    }

    Handle(const Handle& other) = delete;

    Handle(Handle&& other) noexcept
        : instance(other.instance), allocation(std::exchange(other.allocation, VK_NULL_HANDLE)),
          image(std::exchange(other.image, VK_NULL_HANDLE)),
          image_views(std::exchange(other.image_views, {})),
          framebuffer(std::exchange(other.framebuffer, VK_NULL_HANDLE)),
          width(std::exchange(other.width, 0)), height(std::exchange(other.height, 0)),
          levels(std::exchange(other.levels, 0)), layers(std::exchange(other.layers, 0)),
          // Claudhar: the image's shape and size go with it, for RetiredImages.
          format(other.format), usage(other.usage), flags(other.flags), aspect(other.aspect),
          format_list(other.format_list), bytes(std::exchange(other.bytes, 0)) {}

    Handle& operator=(const Handle& other) = delete;

    Handle& operator=(Handle&& other) noexcept {
        if (this == &other)
            return *this;

        allocation = std::exchange(other.allocation, VK_NULL_HANDLE);
        image = std::exchange(other.image, VK_NULL_HANDLE);
        image_views = std::exchange(other.image_views, {});
        framebuffer = std::exchange(other.framebuffer, VK_NULL_HANDLE);
        width = std::exchange(other.width, 0);
        height = std::exchange(other.height, 0);
        levels = std::exchange(other.levels, 0);
        layers = std::exchange(other.layers, 0);
        // Claudhar: the image's shape and size go with it, for RetiredImages.
        format = other.format;
        usage = other.usage;
        flags = other.flags;
        aspect = other.aspect;
        format_list = other.format_list;
        bytes = std::exchange(other.bytes, 0);

        return *this;
    }

    void Create(u32 width, u32 height, u32 levels, VideoCore::TextureType type, vk::Format format,
                vk::ImageUsageFlags usage, vk::ImageCreateFlags flags, vk::ImageAspectFlags aspect,
                bool need_format_list, std::string_view debug_name = {},
                RetiredImages* retired = nullptr, bool reuse = false);

    void Destroy();

    operator bool() const {
        return allocation;
    }

    const Instance& instance;

    VmaAllocation allocation{VK_NULL_HANDLE};
    vk::Image image{VK_NULL_HANDLE};
    std::array<vk::ImageView, ViewType::Max> image_views{};
    vk::Framebuffer framebuffer{VK_NULL_HANDLE};
    u32 width{};
    u32 height{};
    u32 levels{};
    u32 layers{};
    // Claudhar: what the image was created with, after Create's own adjustments, so that
    // RetiredImages hands an image only to a request for exactly the same kind; and the
    // memory the allocator gave it.
    vk::Format format{};
    vk::ImageUsageFlags usage{};
    vk::ImageCreateFlags flags{};
    vk::ImageAspectFlags aspect{};
    bool format_list{};
    u64 bytes{};
};

/**
 * Claudhar: the images of destroyed surfaces, held for a few seconds before their memory is
 * freed, and handed to a new image of exactly the same kind in the meantime.
 *
 * Why: the allocator gives images parts of blocks of up to 256 MiB and frees a block when its
 * last image goes. In Xenoblade's open world the cache destroys a surface and creates one of
 * the same shape many times a second while the player moves; each time a block was freed and
 * allocated again, which took 25-30 ms on Qualcomm's driver and 17 ms on Turnip, up to 45%
 * of every moving second at 4x (docs/analysis/2026-11-29_0.0.10_follow-up_tests.md). Holding
 * the old image until the next one exists keeps its block from emptying, and reusing it
 * removes the image creation altogether. No draw changes: a reused image is used only where
 * a new one would be, and its contents are overwritten before use (see Surface::ScaleUp).
 *
 * Surfaces are destroyed only by the cache's garbage collector once the GPU is done with
 * them, or at shutdown, so a held image is never in use by the GPU. Everything here runs on
 * the emulation thread, which owns the texture cache; nothing is locked.
 */
class RetiredImages {
public:
    RetiredImages() = default;
    ~RetiredImages() = default; // The held handles free their images as they go.

    RetiredImages(const RetiredImages&) = delete;
    RetiredImages& operator=(const RetiredImages&) = delete;

    /// Takes the image of a destroyed surface's handle, if it has one, and frees the oldest
    /// held images while too much memory is held.
    void Retire(Handle&& handle);

    /// Moves a held image of exactly this kind into the empty handle and returns true, or
    /// returns false if none is held. A linear search of a few dozen entries at most.
    bool Take(Handle& handle, u32 width, u32 height, u32 levels, u32 layers, vk::Format format,
              vk::ImageUsageFlags usage, vk::ImageCreateFlags flags, vk::ImageAspectFlags aspect,
              bool format_list);

    /// Called once a frame after the garbage collector: frees images held for HOLD_TIME.
    void TickFrame();

    /// Frees every held image; for an image creation that ran out of memory.
    void FreeAll();

    /// Counts an image created with memory of its own, for the report.
    void CountCreated() {
        ++created;
    }

    /// The memory held and the counts since the last report, for the memory log line; resets
    /// the counts.
    std::string Report();

private:
    /// How long an image is held before its memory is freed. 0.1.0 held it four frames,
    /// about 30 ms at 200%, but Xenoblade, Fire Emblem and Sonic destroy a surface at a scene
    /// change and ask for the same one again 0.3 to 4 seconds later; each time it was freed
    /// (about 10 ms) and created again (about 30 ms) on the emulation thread, a visible pause
    /// (docs/device_logs/2026-12-09_0.1.0_thor_four_games.md). Time, not frames, so that
    /// turbo does not shorten it.
    static constexpr std::chrono::seconds HOLD_TIME{5};
    /// The most memory held. Xenoblade at 4x retires about 17.5 MiB a frame and Dark Moon
    /// at 4x 33 MiB or more; past this the oldest image is freed at once.
    static constexpr u64 MAX_HELD_BYTES = u64{192} << 20;
    /// The most images held, so that Take's linear search stays short however small they are.
    static constexpr std::size_t MAX_HELD_IMAGES = 128;

    struct Entry {
        Handle handle;
        std::chrono::steady_clock::time_point time; ///< When it was retired.
    };

    /// Frees the oldest held image.
    void FreeOldest();

    std::deque<Entry> entries;
    u64 held_bytes = 0;
    // Counts since the last report.
    u32 created = 0;
    u32 retired = 0;
    u32 reused = 0;
    u32 freed = 0;
};

/**
 * Provides texture manipulation functions to the rasterizer cache
 * Separating this into a class makes it easier to abstract graphics API code
 */
class TextureRuntime {
    friend class Surface;

public:
    explicit TextureRuntime(const Instance& instance, Scheduler& scheduler,
                            RenderManager& renderpass_cache, DescriptorUpdateQueue& update_queue,
                            u32 num_swapchain_images);
    ~TextureRuntime();

    const Instance& GetInstance() const {
        return instance;
    }

    Scheduler& GetScheduler() const {
        return scheduler;
    }

    RenderManager& GetRenderpassCache() {
        return renderpass_cache;
    }

    /// Gets an opaque tick-value used to indicate to the garbage collector when a surface was made.
    u64 GetResourceTick();

    /// Gets an opaque tick-value used to indicate to the garbage collector what surfaces can be
    /// safely deleted.
    u64 GetResourceFreeTick();

    /// Submits and waits for current GPU work.
    void Finish();

    /// Maps an internal staging buffer of the provided size for pixel uploads/downloads
    VideoCore::StagingData FindStaging(u32 size, bool upload);

    /// Attempts to reinterpret a rectangle of source to another rectangle of dest
    bool Reinterpret(Surface& source, Surface& dest, const VideoCore::TextureCopy& copy);

    /// Fills the rectangle of the texture with the clear value provided
    bool ClearTexture(Surface& surface, const VideoCore::TextureClear& clear);

    /// Copies a rectangle of src_tex to another rectange of dst_rect
    bool CopyTextures(Surface& source, Surface& dest,
                      std::span<const VideoCore::TextureCopy> copies);

    bool CopyTextures(Surface& source, Surface& dest, const VideoCore::TextureCopy& copy) {
        return CopyTextures(source, dest, std::array{copy});
    }

    /// Blits a rectangle of src_tex to another rectange of dst_rect
    bool BlitTextures(Surface& surface, Surface& dest, const VideoCore::TextureBlit& blit);

    /// Generates mipmaps for all the available levels of the texture
    void GenerateMipmaps(Surface& surface);

    /// Returns true if the provided pixel format needs convertion
    bool NeedsConversion(const Surface& surface) const;

    /// Claudhar: the images of destroyed surfaces, held for reuse; see RetiredImages.
    RetiredImages& Retired() {
        return retired_images;
    }

    /// Claudhar: whether a new surface takes held images (Settings::values.reuse_surface_images,
    /// decided once when the runtime is made). On Qualcomm's own driver taking them keeps
    /// Xenoblade at 226% instead of 186%, its driver needing about 10 ms to destroy and 33 ms
    /// to create an image there; on Turnip v27 it slowed Sonic & All-Stars Racing from about
    /// 130% to 118% (docs/device_logs/2026-12-10_sonic_turnip_bisect.md). Emulation thread.
    bool ReuseForNewSurfaces() const {
        return reuse_for_new_surfaces;
    }

private:
    /// Clears a partial texture rect using a clear rectangle
    void ClearTextureWithRenderpass(Surface& surface, const VideoCore::TextureClear& clear);

private:
    const Instance& instance;
    Scheduler& scheduler;
    RenderManager& renderpass_cache;
    BlitHelper blit_helper;
    StreamBuffer upload_buffer;
    StreamBuffer download_buffer;
    u32 num_swapchain_images;
    // Claudhar: the rasterizer destroys its cache, and with it every surface, before the
    // runtime, so every surface has retired its images here before this frees them.
    RetiredImages retired_images;
    bool reuse_for_new_surfaces; ///< Claudhar: see ReuseForNewSurfaces.
};

class Surface : public VideoCore::SurfaceBase {
    friend class TextureRuntime;

public:
    explicit Surface(TextureRuntime& runtime, const VideoCore::SurfaceParams& params,
                     const VideoCore::SurfaceFlagBits& initial_flag_bits = {});
    explicit Surface(TextureRuntime& runtime, const VideoCore::SurfaceBase& surface,
                     const VideoCore::Material* materal);

    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    Surface(Surface&& o) noexcept = default;
    Surface& operator=(Surface&& o) noexcept = default;

    /// Claudhar: hands the surface's images to the runtime's RetiredImages instead of freeing
    /// them at once. A moved-from surface has none.
    ~Surface();

    vk::ImageAspectFlags Aspect() const noexcept {
        return traits.aspect;
    }

    /// Returns the image at index, otherwise the base image
    vk::Image Image(Type type = Type::Current) const noexcept {
        return handles[type == Type::Current ? current : type].image;
    }

    /// Returns the image view at index, otherwise the base view
    vk::ImageView ImageView(ViewType view_type = ViewType::Sample,
                            Type type = Type::Current) noexcept;

    /// Returns a framebuffer handle for rendering to this surface
    vk::Framebuffer Framebuffer(Type type = Type::Current) noexcept;

    /// Returns width of the surface
    u32 GetWidth() const noexcept {
        return width;
    }

    /// Returns height of the surface
    u32 GetHeight() const noexcept {
        return height;
    }

    /// Returns resolution scale of the surface
    Common::ResolutionScale GetResScale() const noexcept {
        return res_scale;
    }

    /// Returns a copy of the upscaled image handle, used for feedback loops.
    vk::ImageView CopyImageView() noexcept;

    /// Returns the framebuffer view of the surface image
    vk::ImageView FramebufferView() noexcept {
        is_framebuffer = true;
        return ImageView(ViewType::Mip0);
    }

    /// Returns the depth view of the surface image
    vk::ImageView DepthView() noexcept {
        return ImageView(ViewType::Depth);
    }

    /// Returns the stencil view of the surface image
    vk::ImageView StencilView() noexcept {
        return ImageView(ViewType::Stencil);
    }

    /// Returns the R32 image view used for atomic load/store.
    vk::ImageView StorageView() noexcept {
        is_storage = true;
        return ImageView(ViewType::Storage);
    }

    /// Uploads pixel data in staging to a rectangle region of the surface texture
    void Upload(const VideoCore::BufferTextureCopy& upload, const VideoCore::StagingData& staging);

    /// Uploads the custom material to the surface allocation.
    void UploadCustom(const VideoCore::Material* material, u32 level);

    /// Downloads pixel data to staging from a rectangle region of the surface texture
    void Download(const VideoCore::BufferTextureCopy& download,
                  const VideoCore::StagingData& staging);

    /// Scales up the surface to match the new resolution scale.
    void ScaleUp(Common::ResolutionScale new_scale);

    /// Returns the bpp of the internal surface format
    u32 GetInternalBytesPerPixel() const;

    /// Returns the access flags indicative of the surface
    vk::AccessFlags AccessFlags() const noexcept;

    /// Returns the pipeline stage flags indicative of the surface
    vk::PipelineStageFlags PipelineStageFlags() const noexcept;

private:
    /// Performs blit between the scaled/unscaled images
    void BlitScale(const VideoCore::TextureBlit& blit, bool up_scale);

    /// Downloads scaled depth stencil data
    void DepthStencilDownload(const VideoCore::BufferTextureCopy& download,
                              const VideoCore::StagingData& staging);

public:
    TextureRuntime& runtime;
    const Instance& instance;
    Scheduler& scheduler;
    FormatTraits traits;
    std::array<Handle, Type::Num> handles;
    Type current{};
    vk::UniqueImageView depth_view;
    vk::UniqueImageView stencil_view;
    vk::UniqueImageView storage_view;
    bool is_framebuffer{};
    bool is_storage{};
};

class Framebuffer : public VideoCore::FramebufferParams {
public:
    explicit Framebuffer(TextureRuntime& runtime, const VideoCore::FramebufferParams& params,
                         Surface* color, Surface* depth_stencil);
    ~Framebuffer();

    Framebuffer(const Framebuffer&) = delete;
    Framebuffer& operator=(const Framebuffer&) = delete;

    Framebuffer(Framebuffer&& other) noexcept
        : VideoCore::FramebufferParams(std::move(other)), instance(other.instance),
          images(std::exchange(other.images, {})),
          image_views(std::exchange(other.image_views, {})),
          framebuffer(std::exchange(other.framebuffer, VK_NULL_HANDLE)),
          render_pass(std::exchange(other.render_pass, VK_NULL_HANDLE)),
          framebuffer_views(std::move(other.framebuffer_views)),
          aspects(std::exchange(other.aspects, {})),
          formats(std::exchange(
              other.formats, {VideoCore::PixelFormat::Invalid, VideoCore::PixelFormat::Invalid})),
          width(std::exchange(other.width, 0)), height(std::exchange(other.height, 0)),
          res_scale(std::exchange(other.res_scale, {})) {}

    Framebuffer& operator=(Framebuffer&& other) noexcept {
        VideoCore::FramebufferParams::operator=(std::move(other));
        images = std::exchange(other.images, {});
        image_views = std::exchange(other.image_views, {});
        framebuffer = std::exchange(other.framebuffer, VK_NULL_HANDLE);
        render_pass = std::exchange(other.render_pass, VK_NULL_HANDLE);
        framebuffer_views = std::move(other.framebuffer_views);
        aspects = std::exchange(other.aspects, {});
        formats = std::exchange(other.formats,
                                {VideoCore::PixelFormat::Invalid, VideoCore::PixelFormat::Invalid});
        width = std::exchange(other.width, 0);
        height = std::exchange(other.height, 0);
        res_scale = std::exchange(other.res_scale, {});

        return *this;
    }

    VideoCore::PixelFormat Format(VideoCore::SurfaceType type) const noexcept {
        return formats[Index(type)];
    }

    [[nodiscard]] vk::ImageView ImageView(VideoCore::SurfaceType type) const noexcept {
        return image_views[Index(type)];
    }

    [[nodiscard]] vk::Framebuffer Handle() const noexcept {
        return framebuffer;
    }

    [[nodiscard]] std::array<vk::Image, 2> Images() const noexcept {
        return images;
    }

    [[nodiscard]] std::array<vk::ImageAspectFlags, 2> Aspects() const noexcept {
        return aspects;
    }

    [[nodiscard]] vk::RenderPass RenderPass() const noexcept {
        return render_pass;
    }

    Common::ResolutionScale Scale() const noexcept {
        return res_scale;
    }

    /// Claudhar: the framebuffer's size in host pixels, for a render pass that covers it.
    u32 Width() const noexcept {
        return width;
    }

    u32 Height() const noexcept {
        return height;
    }

private:
    const Instance& instance;
    std::array<vk::Image, 2> images{};
    std::array<vk::ImageView, 2> image_views{};
    vk::Framebuffer framebuffer{};
    vk::RenderPass render_pass{};
    std::vector<vk::UniqueImageView> framebuffer_views;
    std::array<vk::ImageAspectFlags, 2> aspects{};
    std::array<VideoCore::PixelFormat, 2> formats{VideoCore::PixelFormat::Invalid,
                                                  VideoCore::PixelFormat::Invalid};
    u32 width{};
    u32 height{};
    Common::ResolutionScale res_scale; // Claudhar: in quarter steps
};

class Sampler {
public:
    Sampler(TextureRuntime& runtime, const VideoCore::SamplerParams& params);
    ~Sampler();

    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;

    Sampler(Sampler&& o) noexcept = default;
    Sampler& operator=(Sampler&& o) noexcept = default;

    [[nodiscard]] vk::Sampler Handle() const noexcept {
        return sampler.get();
    }

private:
    vk::UniqueSampler sampler;
};

class DebugScope {
public:
    template <typename... T>
    explicit DebugScope(TextureRuntime& runtime, Common::Vec4f color,
                        fmt::format_string<T...> format, T... args)
        : DebugScope{runtime, color, fmt::format(format, std::forward<T>(args)...)} {}
    explicit DebugScope(TextureRuntime& runtime, Common::Vec4f color, std::string_view label);
    ~DebugScope();

private:
    Scheduler& scheduler;
    bool has_debug_tool;
};

struct Traits {
    using Runtime = Vulkan::TextureRuntime;
    using Surface = Vulkan::Surface;
    using Sampler = Vulkan::Sampler;
    using Framebuffer = Vulkan::Framebuffer;
    using DebugScope = Vulkan::DebugScope;
};

using RasterizerCache = VideoCore::RasterizerCache<Traits>;

} // namespace Vulkan
