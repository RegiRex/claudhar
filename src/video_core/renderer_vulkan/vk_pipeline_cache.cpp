// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#include <algorithm>
#include <chrono>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>
#include <boost/container/static_vector.hpp>
#ifdef __linux__
#include <sys/resource.h> // Claudhar: getpriority, for the build threads' log lines.
#endif

#include "common/common_paths.h"
#include "common/file_util.h"
#include "common/logging/log.h"
#include "common/microprofile.h"
#include "common/scope_exit.h"
#include "common/settings.h"
#include "common/thread_worker.h"
#include "core/core.h"
#include "core/loader/loader.h"
#include "video_core/pica/shader_setup.h"
#include "video_core/renderer_vulkan/pica_to_vk.h"
#include "video_core/renderer_vulkan/vk_descriptor_update_queue.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#include "video_core/renderer_vulkan/vk_render_manager.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/shader/generator/glsl_fs_shader_gen.h"
#include "video_core/shader/generator/glsl_shader_gen.h"
#include "video_core/shader/generator/spv_fs_shader_gen.h"

using namespace Pica::Shader::Generator;
using Pica::Shader::FSConfig;

MICROPROFILE_DEFINE(Vulkan_Bind, "Vulkan", "Pipeline Bind", MP_RGB(192, 32, 32));

namespace Vulkan {

u32 AttribBytes(Pica::PipelineRegs::VertexAttributeFormat format, u32 size) {
    switch (format) {
    case Pica::PipelineRegs::VertexAttributeFormat::FLOAT:
        return sizeof(float) * size;
    case Pica::PipelineRegs::VertexAttributeFormat::SHORT:
        return sizeof(u16) * size;
    case Pica::PipelineRegs::VertexAttributeFormat::BYTE:
    case Pica::PipelineRegs::VertexAttributeFormat::UBYTE:
        return sizeof(u8) * size;
    }
    return 0;
}

AttribLoadFlags MakeAttribLoadFlag(Pica::PipelineRegs::VertexAttributeFormat format) {
    switch (format) {
    case Pica::PipelineRegs::VertexAttributeFormat::BYTE:
    case Pica::PipelineRegs::VertexAttributeFormat::SHORT:
        return AttribLoadFlags::Sint;
    case Pica::PipelineRegs::VertexAttributeFormat::UBYTE:
        return AttribLoadFlags::Uint;
    default:
        return AttribLoadFlags::Float;
    }
}

// Claudhar: binding 6 holds the fragment ubershader's configuration.
constexpr std::array<vk::DescriptorSetLayoutBinding, 7> BUFFER_BINDINGS = {{
    {0, vk::DescriptorType::eUniformBufferDynamic, 1, vk::ShaderStageFlagBits::eVertex},
    {1, vk::DescriptorType::eUniformBufferDynamic, 1,
     vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eGeometry},
    {2, vk::DescriptorType::eUniformBufferDynamic, 1, vk::ShaderStageFlagBits::eFragment},
    {3, vk::DescriptorType::eUniformTexelBuffer, 1, vk::ShaderStageFlagBits::eFragment},
    {4, vk::DescriptorType::eUniformTexelBuffer, 1, vk::ShaderStageFlagBits::eFragment},
    {5, vk::DescriptorType::eUniformTexelBuffer, 1, vk::ShaderStageFlagBits::eFragment},
    {Claudhar::Shading::UBER_CONFIG_BINDING, vk::DescriptorType::eUniformBufferDynamic, 1,
     vk::ShaderStageFlagBits::eFragment},
}};

// Claudhar: stands in for the fragment shader in an ubershader pipeline's key. Specialized
// pipelines use the FSConfig hash there, which these values do not collide with in practice.
constexpr u64 UberShaderId(const Claudhar::Shading::UberKey& key) {
    return 0xC1A0D4A500000000ULL | key.Index();
}

// Claudhar: how many GPU drivers keep a driver pipeline cache for each title. Games can use
// different drivers, and each driver's file holds the pipelines it compiled for that game.
constexpr std::size_t KEPT_DRIVER_CACHES = 4;

/// Claudhar: the part of a driver pipeline cache's file name that names the GPU driver which
/// wrote it, from the driver's pipeline cache UUID.
std::string DriverName(std::span<const u8> pipeline_cache_uuid) {
    return fmt::format(
        "{:016X}", Common::ComputeHash64(pipeline_cache_uuid.data(), pipeline_cache_uuid.size()));
}

/// Claudhar: has one thread of `workers`, the pool that builds `kind`, log how many threads
/// the pool has and the nice value it runs at, read on that thread: a pool at normal priority
/// sets none and keeps what its threads were started with, so only the thread itself knows.
/// The 0.0.9 logs could not say why specialized builds were slow, and their four threads at
/// nice 10 beside eight at nice 0 are one candidate. Called once per renderer, so once per
/// game session, by the thread that creates it; the line is written from the worker thread.
void LogBuildThreads(Common::ThreadWorker& workers, std::string_view kind) {
    workers.QueueWork([kind, threads = workers.NumWorkers()] {
#ifdef __linux__
        // Linux and Android keep the nice value per thread; 0 names the calling one.
        const int nice = getpriority(PRIO_PROCESS, 0);
#else
        const int nice = 0;
#endif
        // Claudhar log line: three per session, one for each pool that builds during play.
        LOG_INFO(Render_Vulkan,
                 "Claudhar build threads: {}: {} threads at nice {}, of {} hardware threads", kind,
                 threads, nice, std::thread::hardware_concurrency());
    });
}

template <u32 NumTex0>
constexpr std::array<vk::DescriptorSetLayoutBinding, 3> TEXTURE_BINDINGS = {{
    {0, vk::DescriptorType::eCombinedImageSampler, NumTex0,
     vk::ShaderStageFlagBits::eFragment},                                                  // tex0
    {1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment}, // tex1
    {2, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment}, // tex2
}};

constexpr std::array<vk::DescriptorSetLayoutBinding, 2> UTILITY_BINDINGS = {{
    {0, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eFragment}, // shadow_buffer
    {1, vk::DescriptorType::eCombinedImageSampler, 1,
     vk::ShaderStageFlagBits::eFragment}, // tex_normal
}};

PipelineCache::PipelineCache(const Instance& instance_, Scheduler& scheduler_,
                             RenderManager& renderpass_cache_, DescriptorUpdateQueue& update_queue_)
    : instance{instance_}, scheduler{scheduler_}, renderpass_cache{renderpass_cache_},
      update_queue{update_queue_},
      num_worker_threads{std::max(std::thread::hardware_concurrency(), 2U) / 2},
      // Claudhar: specialized pipelines are only an optimization now, so their compiles yield
      // to the emulation thread. Shader workers stay at normal priority: GPU-vertex
      // ubershader pipelines wait for their vertex shaders.
      pipeline_workers{num_worker_threads, "Pipeline workers", {}, Common::ThreadPriority::Low},
      shader_workers{num_worker_threads, "Shader workers"},
      // Claudhar: as many as the pipeline workers (0.0.6; half before). In games whose vertex
      // shaders take seconds to compile, these are what keep draws off the CPU.
      uber_workers{num_worker_threads, "Claudhar ubershaders"},
      descriptor_heaps{
          DescriptorHeap{instance, scheduler.GetMasterSemaphore(), BUFFER_BINDINGS, 32},
          DescriptorHeap{instance, scheduler.GetMasterSemaphore(), TEXTURE_BINDINGS<1>},
          DescriptorHeap{instance, scheduler.GetMasterSemaphore(), UTILITY_BINDINGS, 32}},
      trivial_vertex_shader{
          instance, vk::ShaderStageFlagBits::eVertex,
          GLSL::GenerateTrivialVertexShader(instance.IsShaderClipDistanceSupported(), true)} {
    scheduler.RegisterOnDispatch([this] { update_queue.Flush(); });
    // Claudhar: the pools whose builds the builds line times, named as that line names them.
    LogBuildThreads(pipeline_workers, "specialized pipelines");
    LogBuildThreads(uber_workers, "GPU-vertex ubershader pipelines");
    LogBuildThreads(shader_workers, "shader modules");
    profile = Pica::Shader::Profile{
        .enable_accurate_mul = false,
        .has_separable_shaders = true,
        .has_clip_planes = instance.IsShaderClipDistanceSupported(),
        .has_geometry_shader = instance.UseGeometryShaders(),
        .has_custom_border_color = instance.IsCustomBorderColorSupported(),
        .has_fragment_shader_interlock = instance.IsFragmentShaderInterlockSupported(),
        .has_fragment_shader_barycentric = instance.IsFragmentShaderBarycentricSupported(),
        .has_blend_minmax_factor = false,
        .has_minus_one_to_one_range = false,
        .has_logic_op = !instance.NeedsLogicOpEmulation(),
        .vk_disable_spirv_optimizer = Settings::values.disable_spirv_optimizer.GetValue(),
        .vk_use_spirv_generator = Settings::values.spirv_shader_gen.GetValue(),
        .is_vulkan = true,
    };

    const auto& traits = instance.GetAllTraits();
    size_t i = 0;
    for (const auto& it : traits) {
        profile.vk_format_traits[i].transfer_support = it.transfer_support;
        profile.vk_format_traits[i].blit_support = it.blit_support;
        profile.vk_format_traits[i].attachment_support = it.attachment_support;
        profile.vk_format_traits[i].storage_support = it.storage_support;
        profile.vk_format_traits[i].needs_conversion = it.needs_conversion;
        profile.vk_format_traits[i].needs_emulation = it.needs_emulation;
        profile.vk_format_traits[i].usage_flags = static_cast<u32>(it.usage);
        profile.vk_format_traits[i].aspect_flags = static_cast<u32>(it.aspect);
        profile.vk_format_traits[i].native_format = static_cast<u32>(it.native);
        ++i;
    }

    BuildLayout();
}

void PipelineCache::BuildLayout() {
    std::array<vk::DescriptorSetLayout, NumRasterizerSets> descriptor_set_layouts;
    descriptor_set_layouts[0] = descriptor_heaps[0].Layout();
    descriptor_set_layouts[1] = descriptor_heaps[1].Layout();
    descriptor_set_layouts[2] = descriptor_heaps[2].Layout();

    const vk::PipelineLayoutCreateInfo layout_info = {
        .setLayoutCount = NumRasterizerSets,
        .pSetLayouts = descriptor_set_layouts.data(),
        .pushConstantRangeCount = 0,
        .pPushConstantRanges = nullptr,
    };
    pipeline_layout = instance.GetDevice().createPipelineLayoutUnique(layout_info);
}

PipelineCache::~PipelineCache() {
    // Claudhar: drops the builds nobody started and waits for the rest. It waited for every
    // queued build, which with dozens of multi-second compiles froze the app on exit.
    StopBackgroundWork();
    SaveDriverPipelineDiskCache();
    // Claudhar: keeps the ubershader variants that were created during play.
    SaveUberPipelineCache();
    LOG_INFO(Render_Vulkan, "Claudhar shading at exit: {}", ledger.Summary());
}

void PipelineCache::LoadCache(const std::atomic_bool& stop_loading,
                              const VideoCore::DiskResourceLoadCallback& callback) {
    // Claudhar: the setting is per game, so it is read for the game being loaded.
    preparing = Settings::values.claudhar_prepare_before_start.GetValue();
    LoadDriverPipelineDiskCache(stop_loading, callback);
    LoadDiskCache(stop_loading, callback);
    // Claudhar: the ubershader must be ready before the first draw.
    PrepareUbershaders(stop_loading, callback);
    if (std::exchange(preparing, false)) {
        PreparePipelines(stop_loading, callback);
    }
}

// Claudhar: see the header. The pipelines were created by the disk cache, which keeps them;
// building them here instead of on the background workers uses every core, at normal
// priority, while nothing else runs.
void PipelineCache::PreparePipelines(const std::atomic_bool& stop_loading,
                                     const VideoCore::DiskResourceLoadCallback& callback) {
    const std::vector<GraphicsPipeline*> pipelines = std::exchange(to_prepare, {});
    if (pipelines.empty()) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    std::atomic<std::size_t> finished{0};
    Common::ThreadWorker workers{std::max(std::thread::hardware_concurrency(), 1U),
                                 "Claudhar prepare"};
    for (GraphicsPipeline* const pipeline : pipelines) {
        workers.QueueWork([pipeline, &finished, &stop_loading] {
            // When the player quits while loading, the rest are left for SelectPipeline.
            if (!stop_loading) {
                pipeline->Build();
            }
            finished.fetch_add(1, std::memory_order_relaxed);
        });
    }
    // Report the progress on the loading screen while they build.
    while (finished.load(std::memory_order_relaxed) < pipelines.size()) {
        if (callback) {
            callback(VideoCore::LoadCallbackStage::Build, finished.load(std::memory_order_relaxed),
                     pipelines.size(), "Pipelines");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    }
    workers.WaitForRequests();
    LOG_INFO(Render_Vulkan, "Claudhar: built {} pipelines before starting in {} ms",
             pipelines.size(),
             std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now() - start)
                 .count());
}

// Claudhar: see the header.
void PipelineCache::StopBackgroundWork() {
    // Pipelines nobody has started building are of no use any more: those of the disk cache
    // are recorded there and are built again at the next start. Shader modules are left to
    // finish, since a running build may be waiting for one, and each takes milliseconds.
    pipeline_workers.DropPendingRequests();
    uber_workers.DropPendingRequests();
    pipeline_workers.WaitForRequests();
    uber_workers.WaitForRequests();
    shader_workers.WaitForRequests();
}

void PipelineCache::SwitchCache(u64 title_id, const std::atomic_bool& stop_loading,
                                const VideoCore::DiskResourceLoadCallback& callback) {
    if (GetProgramID() == title_id) {
        LOG_DEBUG(Render_Vulkan,
                  "Skipping pipeline cache switch - already using cache for title_id={:016X}",
                  title_id);
        return;
    }

    // Make sure we have a valid pipeline cache before switching
    if (!driver_pipeline_cache) {
        vk::PipelineCacheCreateInfo cache_info{};
        try {
            driver_pipeline_cache = instance.GetDevice().createPipelineCacheUnique(cache_info);
        } catch (const vk::SystemError& err) {
            LOG_ERROR(Render_Vulkan, "Failed to create pipeline cache: {}", err.what());
            return;
        }
    }

    LOG_INFO(Render_Vulkan, "Switching pipeline cache to title_id={:016X}", title_id);

    // Save current driver cache, update program ID and load the new driver cache
    SaveDriverPipelineDiskCache();
    SetProgramID(title_id);
    LoadDriverPipelineDiskCache(stop_loading, nullptr);

    // Switch the disk shader cache after driver cache is switched
    SwitchDiskCache(title_id, stop_loading, callback);
}

void PipelineCache::LoadDriverPipelineDiskCache(
    const std::atomic_bool& stop_loading, const VideoCore::DiskResourceLoadCallback& callback) {
    vk::PipelineCacheCreateInfo cache_info{};
    driver_cache_loaded = false; // Claudhar: set below once a file's contents are in use.

    if (callback) {
        callback(VideoCore::LoadCallbackStage::Build, 0, 1, "Driver Pipeline Cache");
    }

    auto load_cache = [this, &cache_info, &callback](bool allow_fallback) {
        const vk::Device device = instance.GetDevice();
        try {
            driver_pipeline_cache = device.createPipelineCacheUnique(cache_info);
        } catch (const vk::SystemError& err) {
            LOG_ERROR(Render_Vulkan, "Failed to create pipeline cache: {}", err.what());
            if (allow_fallback) {
                // Fall back to empty cache
                cache_info.initialDataSize = 0;
                cache_info.pInitialData = nullptr;
                try {
                    driver_pipeline_cache = device.createPipelineCacheUnique(cache_info);
                } catch (const vk::SystemError& err) {
                    LOG_ERROR(Render_Vulkan, "Failed to create fallback pipeline cache: {}",
                              err.what());
                }
            }
        }
        if (callback) {
            callback(VideoCore::LoadCallbackStage::Build, 1, 1, "Driver Pipeline Cache");
        }
    };

    // Try to load existing pipeline cache if disk cache is enabled and directories exist
    if (!Settings::values.use_disk_shader_cache || !EnsureDirectories()) {
        load_cache(false);
        return;
    }

    // Try to load existing pipeline cache for this game/device combination
    // Claudhar: and for this GPU driver; see TidyDriverPipelineCaches.
    TidyDriverPipelineCaches();
    const u64 program_id = GetProgramID();
    const auto cache_file_path = DriverPipelineCachePath();

    std::vector<u8> cache_data;
    FileUtil::IOFile cache_file{cache_file_path, "rb"};

    if (!cache_file.IsOpen()) {
        LOG_INFO(Render_Vulkan, "No pipeline cache found for title_id={:016X}", program_id);
        load_cache(false);
        return;
    }

    const u64 cache_file_size = cache_file.GetSize();
    cache_data.resize(cache_file_size);

    if (cache_file.ReadBytes(cache_data.data(), cache_file_size) != cache_file_size) {
        LOG_ERROR(Render_Vulkan, "Error reading pipeline cache");
        load_cache(false);
        return;
    }

    if (!IsCacheValid(cache_data)) {
        LOG_WARNING(Render_Vulkan, "Pipeline cache invalid, removing");
        cache_file.Close();
        FileUtil::Delete(cache_file_path);
        load_cache(false);
        return;
    }

    LOG_INFO(Render_Vulkan, "Loading pipeline cache for title_id={:016X} with size {} KB",
             program_id, cache_file_size / 1024);

    cache_info.initialDataSize = cache_file_size;
    cache_info.pInitialData = cache_data.data();
    load_cache(true);
    // Claudhar: load_cache clears the data when the driver refused it and fell back to an
    // empty cache.
    driver_cache_loaded = driver_pipeline_cache && cache_info.initialDataSize != 0;
}

void PipelineCache::SaveDriverPipelineDiskCache() {
    // Save Vulkan pipeline cache
    if (!Settings::values.use_disk_shader_cache || !driver_pipeline_cache) {
        return;
    }

    // Include both device info and program id in cache path to handle both GPU changes and
    // different games
    // Claudhar: and the GPU driver, so each driver a game uses keeps its own pipelines.
    const auto cache_file_path = DriverPipelineCachePath();

    FileUtil::IOFile cache_file{cache_file_path, "wb"};
    if (!cache_file.IsOpen()) {
        LOG_ERROR(Render_Vulkan, "Unable to open pipeline cache for writing");
        return;
    }

    const vk::Device device = instance.GetDevice();
    const auto cache_data = device.getPipelineCacheData(*driver_pipeline_cache);
    if (cache_file.WriteBytes(cache_data.data(), cache_data.size()) != cache_data.size()) {
        LOG_ERROR(Render_Vulkan, "Error during pipeline cache write");
        return;
    }
}

// Claudhar: see the header.
std::string PipelineCache::DriverPipelineCachePath() const {
    return fmt::format("{}{:016X}-{:X}{:X}-{}.bin", GetPipelineCacheDir(), GetProgramID(),
                       instance.GetVendorID(), instance.GetDeviceID(),
                       DriverName(instance.GetPipelineCacheUUID()));
}

// Claudhar: see the header. Runs while a title's caches load, before play or at a title
// switch, so the directory scan is not in the draw path.
void PipelineCache::TidyDriverPipelineCaches() const {
    const std::string dir = GetPipelineCacheDir();
    const std::string title = fmt::format("{:016X}-{:X}{:X}", GetProgramID(),
                                          instance.GetVendorID(), instance.GetDeviceID());

    // A file from before 0.0.5 has no driver in its name. Its header says which driver wrote
    // it, so it is kept for that driver instead of being thrown away by the next one.
    const std::string old_path = dir + title + ".bin";
    if (FileUtil::Exists(old_path)) {
        vk::PipelineCacheHeaderVersionOne header{};
        FileUtil::IOFile file{old_path, "rb"};
        const bool read = file.ReadBytes(&header, sizeof(header)) == sizeof(header);
        file.Close();
        const std::string path =
            fmt::format("{}{}-{}.bin", dir, title, DriverName(header.pipelineCacheUUID));
        if (!read || FileUtil::Exists(path) || !FileUtil::Rename(old_path, path)) {
            FileUtil::Delete(old_path);
        } else {
            LOG_INFO(Render_Vulkan, "Claudhar: driver pipeline cache {} kept for its driver",
                     old_path);
        }
    }

    // The drivers with a file for this title: the loaded one first, then the others in the
    // order they were last used, which the list file records (file times are not reliable
    // through Android's storage access), then any the list does not know.
    std::vector<std::string> on_disk;
    FileUtil::ForeachDirectoryEntry(
        nullptr, dir, [&](u64*, const std::string&, const std::string& name) {
            // <title>-<16 hex digits>.bin
            if (name.size() == title.size() + 21 && name.starts_with(title + "-") &&
                name.ends_with(".bin")) {
                on_disk.push_back(name.substr(title.size() + 1, 16));
            }
            return true;
        });
    std::vector<std::string> drivers{DriverName(instance.GetPipelineCacheUUID())};
    const auto add = [&drivers](const std::string& driver) {
        if (std::find(drivers.begin(), drivers.end(), driver) == drivers.end()) {
            drivers.push_back(driver);
        }
    };
    const std::string list_path = dir + title + ".drivers";
    std::string listed;
    FileUtil::ReadFileToString(true, list_path, listed);
    std::istringstream lines{listed};
    for (std::string line; std::getline(lines, line);) {
        if (std::find(on_disk.begin(), on_disk.end(), line) != on_disk.end()) {
            add(line);
        }
    }
    std::for_each(on_disk.begin(), on_disk.end(), add);

    // Forget the least recently used drivers beyond the kept number.
    for (std::size_t i = KEPT_DRIVER_CACHES; i < drivers.size(); ++i) {
        LOG_INFO(Render_Vulkan, "Claudhar: deleting the pipeline cache of an unused driver {}",
                 drivers[i]);
        FileUtil::Delete(fmt::format("{}{}-{}.bin", dir, title, drivers[i]));
    }
    drivers.resize(std::min(drivers.size(), KEPT_DRIVER_CACHES));
    std::string text;
    for (const std::string& driver : drivers) {
        text += driver + '\n';
    }
    FileUtil::WriteStringToFile(true, list_path, text);
}

void PipelineCache::LoadDiskCache(const std::atomic_bool& stop_loading,
                                  const VideoCore::DiskResourceLoadCallback& callback) {

    disk_caches.clear();
    curr_disk_cache =
        disk_caches.emplace_back(std::make_shared<ShaderDiskCache>(*this, GetProgramID()));

    curr_disk_cache->Init(stop_loading, callback);
}

void PipelineCache::SwitchDiskCache(u64 title_id, const std::atomic_bool& stop_loading,
                                    const VideoCore::DiskResourceLoadCallback& callback) {
    // NOTE: curr_disk_cache can be null if emulation restarted without calling
    // LoadDefaultDiskResources

    // Check if the current cache is for the specified TID.
    if (curr_disk_cache && curr_disk_cache->GetProgramID() == title_id) {
        return;
    }

    // Search for an existing manager
    size_t new_pos = 0;
    for (new_pos = 0; new_pos < disk_caches.size(); new_pos++) {
        if (disk_caches[new_pos]->GetProgramID() == title_id) {
            break;
        }
    }
    // Manager does not exist, create it and append to the end
    if (new_pos >= disk_caches.size()) {
        new_pos = disk_caches.size();
        auto& new_manager =
            disk_caches.emplace_back(std::make_shared<ShaderDiskCache>(*this, title_id));

        new_manager->Init(stop_loading, callback);
    }

    auto is_applet = [](u64 tid) {
        constexpr u32 APPLET_TID_HIGH = 0x00040030;
        return static_cast<u32>(tid >> 32) == APPLET_TID_HIGH;
    };

    bool prev_applet = curr_disk_cache ? is_applet(curr_disk_cache->GetProgramID()) : false;
    bool new_applet = is_applet(disk_caches[new_pos]->GetProgramID());
    curr_disk_cache = disk_caches[new_pos];

    // Claudhar: the caches erased below own shaders and pipelines that worker threads may
    // still be compiling, and their jobs point into them. Let those jobs finish first. This
    // runs while the system switches titles, not during play.
    const bool erases = std::any_of(disk_caches.begin(), disk_caches.end(), [&](const auto& c) {
        return c != disk_caches.front() && c != curr_disk_cache &&
               (!new_applet || (prev_applet && is_applet(c->GetProgramID())));
    });
    if (erases) {
        uber_workers.WaitForRequests();
        pipeline_workers.WaitForRequests();
        shader_workers.WaitForRequests();
    }

    if (prev_applet) {
        // If we came from an applet, clean up all other applets
        for (auto it = disk_caches.begin(); it != disk_caches.end();) {
            if (it == disk_caches.begin() || *it == curr_disk_cache ||
                !is_applet((*it)->GetProgramID())) {
                it++;
                continue;
            }
            it = disk_caches.erase(it);
        }
    }
    if (!new_applet) {
        // If we are going into a non-applet, clean up everything
        for (auto it = disk_caches.begin(); it != disk_caches.end();) {
            if (it == disk_caches.begin() || *it == curr_disk_cache) {
                it++;
                continue;
            }
            it = disk_caches.erase(it);
        }
    }
}

// Claudhar: see the header. Nothing here waits for a compile or drops a draw.
FragmentPath PipelineCache::SelectPipeline(PipelineInfo& info, bool gpu_vertices, bool specialize) {
    MICROPROFILE_SCOPE(Vulkan_Bind);

    for (u32 i = 0; i < MAX_SHADER_STAGES; i++) {
        info.state.shader_ids[i] = shader_hashes[i];
    }

    GraphicsPipeline* specialized = nullptr;
    if (specialize) {
        specialized = curr_disk_cache->GetPipeline(info);
        if (specialized->IsDone() || TryBuildCached(specialized)) {
            specialized->MarkUsed(frame, scheduler.CurrentTick()); // Claudhar: see TickFrame.
            selected_pipeline = specialized;
            uber_selected = false;
            return FragmentPath::Specialized;
        }
    }

    // A GPU-vertex draw keeps its own vertex shader and borrows the ubershader for its
    // fragments. That pipeline is compiled once per vertex shader rather than per fragment
    // configuration, so it is ready long before most specialized ones. Until it is, the
    // draw's vertices are shaded on the CPU, which is much slower.
    if (gpu_vertices) {
        GraphicsPipeline* const pipeline = GpuVertexUberPipeline(info);
        if (!pipeline) {
            // The specialized build waits until this one is built: both compile the draw's
            // vertex shader, which in some games takes seconds (Dark Moon on Qualcomm's
            // driver), and only this one takes the draw off the CPU. Queued together, it
            // waited behind the specialized builds while the CPU shaded nearly every draw.
            ++ledger.cpu_vertex_fallbacks;
            return FragmentPath::CpuVertices;
        }
        if (specialized) {
            specialized->BuildInBackground(ledger.building);
        }
        selected_pipeline = pipeline;
        uber_selected = true;
        return FragmentPath::Ubershader;
    }
    if (specialized) {
        specialized->BuildInBackground(ledger.building);
    }
    selected_pipeline = UberPipeline(info);
    uber_selected = true;
    return FragmentPath::Ubershader;
}

GraphicsPipeline* PipelineCache::GpuVertexUberPipeline(const PipelineInfo& info) {
    const auto key = Claudhar::Shading::MakeUberKey(*fs_config, fs_user, profile);
    Shader* const ubershader = uber_shaders[key.Index()].get();
    if (!ubershader) {
        // Only a custom-texture variant turned on after loading; the CPU retry compiles it.
        return nullptr;
    }
    PipelineInfo uber_info = info;
    uber_info.state.shader_ids[ProgramType::FS] = UberShaderId(key);
    GraphicsPipeline* const pipeline =
        curr_disk_cache->GetGpuVertexUberPipeline(uber_info, ubershader, &uber_workers);
    if (pipeline->IsDone() || TryBuildCached(pipeline)) {
        pipeline->MarkUsed(frame, scheduler.CurrentTick()); // Claudhar: see TickFrame.
        return pipeline;
    }
    pipeline->BuildInBackground(ledger.building_ubershaders);
    return nullptr;
}

// Claudhar: see the header.
void PipelineCache::TickFrame() {
    static constexpr u64 SWEEP_FRAMES = 60;
    static constexpr u64 IDLE_FRAMES = 600;
    if (++frame % SWEEP_FRAMES != 0 || frame < IDLE_FRAMES || !curr_disk_cache) {
        return;
    }
    const u32 freed = curr_disk_cache->FreeIdlePipelines(frame - IDLE_FRAMES);
    if (freed > 0) {
        // A new pipeline may be created at a destroyed one's address; the next draw binds.
        current_pipeline = nullptr;
        selected_pipeline = nullptr;
        freed_uber_pipelines += freed;
    }
}

// Claudhar: see the header.
std::string PipelineCache::TakeFreedReport() {
    const u32 freed = std::exchange(freed_uber_pipelines, 0);
    return freed ? fmt::format("; {} idle pipelines destroyed", freed) : std::string{};
}

bool PipelineCache::TryBuildCached(GraphicsPipeline* pipeline) {
    // A queued pipeline is checked on every draw until it is built; that is not a lookup.
    // Nor is one the driver cache already turned down, whose build may not be queued yet
    // (see SelectPipeline).
    if (pipeline->IsQueued() || pipeline->MissedDriverCache()) {
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    const bool built = pipeline->TryBuildCached();
    ledger.CountPipelineCreation(std::chrono::steady_clock::now() - start, built);
    return built;
}

bool PipelineCache::TakeUberConfig(Claudhar::Shading::UberConfig& out) {
    if (!uber_selected || (taken_uber_config && *taken_uber_config == *fs_config)) {
        return false;
    }
    Pica::Shader::FSConfig applied = *fs_config;
    applied.ApplyProfile(profile);
    out = Claudhar::Shading::MakeUberConfig(applied);
    taken_uber_config = fs_config;
    return true;
}

GraphicsPipeline* PipelineCache::UberPipeline(const PipelineInfo& info) {
    using Claudhar::Shading::UberKey;
    const UberKey key = Claudhar::Shading::MakeUberKey(*fs_config, fs_user, profile);
    if (!uber_pipeline_cache || !uber_shaders[key.Index()]) {
        // Only custom textures turned on after loading can need a variant that was not
        // prepared; compiling it now is a wait, and is counted as one.
        ++ledger.compile_waits;
        LOG_WARNING(Render_Vulkan, "Claudhar: compiling ubershader variant {} during play",
                    key.Index());
        if (!uber_pipeline_cache) {
            LoadUberPipelineCache();
        }
        uber_shaders[key.Index()] =
            std::make_unique<Shader>(instance, vk::ShaderStageFlagBits::eFragment,
                                     Claudhar::Shading::GenerateFragmentUbershader(key, profile));
    }

    PipelineInfo uber_info = info;
    uber_info.state.shader_ids = {0, UberShaderId(key), 0};
    auto [it, inserted] = uber_pipelines.try_emplace(uber_info.state.OptimizedHash(instance));
    if (inserted) {
        it.value() = std::make_unique<GraphicsPipeline>(
            instance, renderpass_cache, uber_info, *uber_pipeline_cache, *pipeline_layout,
            std::array<Shader*, MAX_SHADER_STAGES>{&trivial_vertex_shader,
                                                   uber_shaders[key.Index()].get(), nullptr},
            &pipeline_workers);
    }
    GraphicsPipeline* const pipeline = it.value().get();
    if (!pipeline->IsDone() && !TryBuildCached(pipeline)) {
        // The driver needed to compile for fixed state the preparation did not cover. The
        // first few are logged with that state so the preparation can include it.
        ++ledger.compile_waits;
        if (ledger.compile_waits <= 16) {
            const auto& state = uber_info.state;
            LOG_WARNING(Render_Vulkan,
                        "Claudhar: ubershader pipeline compiled during play: variant {}, color {}, "
                        "depth {}, blend {} {:08x}, write mask {:x}, logic op {}",
                        key.Index(), VideoCore::PixelFormatAsString(state.attachments.color),
                        VideoCore::PixelFormatAsString(state.attachments.depth),
                        state.blending.blend_enable, state.blending.value,
                        state.blending.color_write_mask, state.blending.logic_op);
        }
        const auto start = std::chrono::steady_clock::now();
        pipeline->Build();
        ledger.CountPipelineCreation(std::chrono::steady_clock::now() - start, true);
    }
    return pipeline;
}

void PipelineCache::PrepareUbershaders(const std::atomic_bool& stop_loading,
                                       const VideoCore::DiskResourceLoadCallback& callback) {
    using Claudhar::Shading::UberKey;
    using VideoCore::PixelFormat;
    if (uber_pipeline_cache) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    if (callback) {
        callback(VideoCore::LoadCallbackStage::Build, 0, 1, "Ubershaders");
    }

    // Custom normal maps come only from custom textures, and only GLSL shaders read them.
    std::vector<UberKey> keys;
    std::vector<std::string> sources;
    for (u32 i = 0; i < UberKey::NUM_VARIANTS; ++i) {
        const UberKey key = UberKey::FromIndex(i);
        if (key.custom_normal && !(Settings::values.custom_textures.GetValue() &&
                                   Claudhar::Shading::UsesGlslSemantics(key, profile))) {
            continue;
        }
        keys.push_back(key);
        sources.push_back(Claudhar::Shading::GenerateFragmentUbershader(key, profile));
    }
    u64 sources_hash = 0;
    for (const auto& source : sources) {
        sources_hash =
            Common::HashCombine(sources_hash, Common::ComputeHash64(source.data(), source.size()));
    }
    // One file per driver as well: games can use different GPU drivers, and a cache made by
    // one is rejected by another, which would compile everything again at each switch.
    const auto driver = instance.GetPipelineCacheUUID();
    uber_pipeline_cache_path =
        fmt::format("{}claudhar-ubershader-{:016X}-{:016X}.bin", GetPipelineCacheDir(),
                    sources_hash, Common::ComputeHash64(driver.data(), driver.size()));
    LoadUberPipelineCache();

    // Compile the variants on every core, then create each one's pipeline for every render
    // target format pair. Pipelines that differ only in other fixed state (blending, write
    // mask, logic op) are created from this cache without compiling when first drawn.
    Common::ThreadWorker workers{std::max(std::thread::hardware_concurrency(), 1U),
                                 "Claudhar prepare"};
    const vk::Device device = instance.GetDevice();
    for (std::size_t i = 0; i < keys.size(); ++i) {
        auto& shader = uber_shaders[keys[i].Index()];
        shader = std::make_unique<Shader>(instance);
        workers.QueueWork([shader = shader.get(), source = std::move(sources[i]), device] {
            shader->module =
                CompileSPV(CompileGLSL(source, vk::ShaderStageFlagBits::eFragment), device);
            shader->MarkDone();
        });
    }
    workers.WaitForRequests();
    if (stop_loading) {
        return;
    }

    // The first format pair of each variant is built alone, so the driver compiles each
    // variant once; the other pairs then come from the cache instead of compiling the same
    // shader on several cores at once.
    constexpr std::array colors{PixelFormat::RGBA8,  PixelFormat::RGB8,  PixelFormat::RGB5A1,
                                PixelFormat::RGB565, PixelFormat::RGBA4, PixelFormat::Invalid};
    constexpr std::array depths{PixelFormat::D24S8, PixelFormat::D16, PixelFormat::D24,
                                PixelFormat::Invalid};
    const auto uber_info = [this](const UberKey& key, PixelFormat color, PixelFormat depth) {
        PipelineInfo info{};
        info.state.shader_ids = {0, UberShaderId(key), 0};
        info.state.blending.color_write_mask = 0xF;
        info.state.blending.logic_op = Pica::FramebufferRegs::LogicOp::Copy;
        info.state.attachments = {color, depth};
        info.state.vertex_layout = software_layout;
        info.state.rasterization.topology.Assign(Pica::PipelineRegs::TriangleTopology::List);
        return info;
    };
    u32 pipelines = 0;
    for (const bool first_pair : {true, false}) {
        for (const UberKey& key : keys) {
            bool first = true;
            for (const PixelFormat color : colors) {
                for (const PixelFormat depth : depths) {
                    // Shadow-map rendering draws without a depth target.
                    if ((color == PixelFormat::Invalid && depth == PixelFormat::Invalid) ||
                        (key.shadow_rendering && depth != PixelFormat::Invalid)) {
                        continue;
                    }
                    const bool is_first = std::exchange(first, false);
                    if (is_first != first_pair) {
                        continue;
                    }
                    const PipelineInfo info = uber_info(key, color, depth);
                    auto [it, inserted] =
                        uber_pipelines.try_emplace(info.state.OptimizedHash(instance));
                    if (!inserted) {
                        continue;
                    }
                    it.value() = std::make_unique<GraphicsPipeline>(
                        instance, renderpass_cache, info, *uber_pipeline_cache, *pipeline_layout,
                        std::array<Shader*, MAX_SHADER_STAGES>{
                            &trivial_vertex_shader, uber_shaders[key.Index()].get(), nullptr},
                        &pipeline_workers);
                    workers.QueueWork([pipeline = it.value().get()] { pipeline->Build(); });
                    ++pipelines;
                }
            }
        }
        workers.WaitForRequests();
    }
    SaveUberPipelineCache();

    // Claudhar: on Qualcomm's driver each pipeline holding the ubershader takes about 24 MiB
    // that the process's memory does not show (docs/analysis/2026-11-29_0.0.10_follow-up_
    // tests.md, part 6). One more pipeline of the first variant is compiled, without the
    // cache, to log what the driver compiled it to and what it held for it, and destroyed to
    // log whether that comes back. It takes one compile while the game loads.
    if (instance.IsPipelineExecutableInfoSupported() && !keys.empty() && !stop_loading) {
        const u64 before = instance.DriverPipelineBytes();
        auto probe = std::make_unique<GraphicsPipeline>(
            instance, renderpass_cache, uber_info(keys[0], PixelFormat::RGBA8, PixelFormat::D24S8),
            vk::PipelineCache{}, *pipeline_layout,
            std::array<Shader*, MAX_SHADER_STAGES>{&trivial_vertex_shader,
                                                   uber_shaders[keys[0].Index()].get(), nullptr},
            nullptr);
        probe->Build(false, true);
        const u64 built = instance.DriverPipelineBytes();
        LOG_INFO(Render_Vulkan, "Claudhar: ubershader pipeline compiled to {}",
                 probe->Statistics());
        probe.reset();
        LOG_INFO(Render_Vulkan,
                 "Claudhar: the driver held {} KiB more for it; {} KiB came back when destroyed",
                 (static_cast<s64>(built) - static_cast<s64>(before)) >> 10,
                 (static_cast<s64>(built) - static_cast<s64>(instance.DriverPipelineBytes())) >>
                     10);
    }
    if (callback) {
        callback(VideoCore::LoadCallbackStage::Build, 1, 1, "Ubershaders");
    }
    LOG_INFO(Render_Vulkan, "Claudhar: prepared {} ubershader variants and {} pipelines in {} ms",
             keys.size(), pipelines,
             std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now() - start)
                 .count());
}

void PipelineCache::LoadUberPipelineCache() {
    std::vector<u8> data;
    if (Settings::values.use_disk_shader_cache && EnsureDirectories() &&
        !uber_pipeline_cache_path.empty()) {
        // Caches made for earlier ubershader sources are of no further use; those of other
        // drivers for the same sources are kept.
        const std::string current = uber_pipeline_cache_path.substr(GetPipelineCacheDir().size());
        const std::string sources = current.substr(0, current.rfind('-') + 1);
        FileUtil::ForeachDirectoryEntry(
            nullptr, GetPipelineCacheDir(),
            [&sources](u64*, const std::string& directory, const std::string& name) {
                if (name.starts_with("claudhar-ubershader-") && !name.starts_with(sources)) {
                    FileUtil::Delete(directory + DIR_SEP + name);
                }
                return true;
            });
        FileUtil::IOFile file{uber_pipeline_cache_path, "rb"};
        if (file.IsOpen()) {
            data.resize(file.GetSize());
            if (file.ReadBytes(data.data(), data.size()) != data.size() || !IsCacheValid(data)) {
                data.clear();
            }
        }
    }
    const vk::Device device = instance.GetDevice();
    try {
        uber_pipeline_cache = device.createPipelineCacheUnique(
            {.initialDataSize = data.size(), .pInitialData = data.data()});
    } catch (const vk::SystemError& err) {
        LOG_ERROR(Render_Vulkan, "Claudhar: ubershader pipeline cache rejected: {}", err.what());
        uber_pipeline_cache = device.createPipelineCacheUnique({});
    }
}

void PipelineCache::SaveUberPipelineCache() {
    if (!Settings::values.use_disk_shader_cache || !uber_pipeline_cache ||
        uber_pipeline_cache_path.empty()) {
        return;
    }
    const auto data = instance.GetDevice().getPipelineCacheData(*uber_pipeline_cache);
    FileUtil::IOFile file{uber_pipeline_cache_path, "wb"};
    if (!file.IsOpen() || file.WriteBytes(data.data(), data.size()) != data.size()) {
        LOG_ERROR(Render_Vulkan, "Claudhar: could not save the ubershader pipeline cache");
    }
}

void PipelineCache::BindPipeline(PipelineInfo& info) {
    GraphicsPipeline* const pipeline = selected_pipeline;
    const bool is_dirty = scheduler.IsStateDirty(StateFlags::Pipeline);
    const bool pipeline_dirty = (current_pipeline != pipeline) || is_dirty;
    scheduler.Record([this, is_dirty, pipeline_dirty, pipeline,
                      current_dynamic = current_info.dynamic_info, dynamic = info.dynamic_info,
                      descriptor_sets = bound_descriptor_sets, offsets = offsets,
                      current_rasterization = current_info.state.rasterization,
                      current_depth_stencil = current_info.state.depth_stencil,
                      rasterization = info.state.rasterization,
                      depth_stencil = info.state.depth_stencil](vk::CommandBuffer cmdbuf) {
        if (dynamic.viewport != current_dynamic.viewport || is_dirty) {
            const vk::Viewport vk_viewport = {
                .x = static_cast<f32>(dynamic.viewport.left),
                .y = static_cast<f32>(dynamic.viewport.top),
                .width = static_cast<f32>(dynamic.viewport.GetWidth()),
                .height = static_cast<f32>(dynamic.viewport.GetHeight()),
                .minDepth = 0.f,
                .maxDepth = 1.f,
            };
            cmdbuf.setViewport(0, vk_viewport);
        }

        if (dynamic.scissor != current_dynamic.scissor || is_dirty) {
            const vk::Rect2D scissor = {
                .offset{
                    .x = static_cast<s32>(dynamic.scissor.left),
                    .y = static_cast<s32>(dynamic.scissor.bottom),
                },
                .extent{
                    .width = dynamic.scissor.GetWidth(),
                    .height = dynamic.scissor.GetHeight(),
                },
            };
            cmdbuf.setScissor(0, scissor);
        }

        if (dynamic.stencil_compare_mask != current_dynamic.stencil_compare_mask || is_dirty) {
            cmdbuf.setStencilCompareMask(vk::StencilFaceFlagBits::eFrontAndBack,
                                         dynamic.stencil_compare_mask);
        }

        if (dynamic.stencil_write_mask != current_dynamic.stencil_write_mask || is_dirty) {
            cmdbuf.setStencilWriteMask(vk::StencilFaceFlagBits::eFrontAndBack,
                                       dynamic.stencil_write_mask);
        }

        if (dynamic.stencil_reference != current_dynamic.stencil_reference || is_dirty) {
            cmdbuf.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack,
                                       dynamic.stencil_reference);
        }

        if (dynamic.blend_color != current_dynamic.blend_color || is_dirty) {
            const Common::Vec4f color = PicaToVK::ColorRGBA8(dynamic.blend_color);
            cmdbuf.setBlendConstants(color.AsArray());
        }

        if (instance.IsExtendedDynamicStateSupported()) {
            const bool needs_flip =
                rasterization.flip_viewport != current_rasterization.flip_viewport;
            if (rasterization.cull_mode != current_rasterization.cull_mode || needs_flip ||
                is_dirty) {
                cmdbuf.setCullModeEXT(
                    PicaToVK::CullMode(rasterization.cull_mode, rasterization.flip_viewport));
                cmdbuf.setFrontFaceEXT(PicaToVK::FrontFace(rasterization.cull_mode));
            }

            if (depth_stencil.depth_compare_op != current_depth_stencil.depth_compare_op ||
                is_dirty) {
                cmdbuf.setDepthCompareOpEXT(PicaToVK::CompareFunc(depth_stencil.depth_compare_op));
            }

            if (depth_stencil.depth_test_enable != current_depth_stencil.depth_test_enable ||
                is_dirty) {
                cmdbuf.setDepthTestEnableEXT(depth_stencil.depth_test_enable);
            }

            if (depth_stencil.depth_write_enable != current_depth_stencil.depth_write_enable ||
                is_dirty) {
                cmdbuf.setDepthWriteEnableEXT(depth_stencil.depth_write_enable);
            }

            if (rasterization.topology != current_rasterization.topology || is_dirty) {
                cmdbuf.setPrimitiveTopologyEXT(PicaToVK::PrimitiveTopology(rasterization.topology));
            }

            if (depth_stencil.stencil_test_enable != current_depth_stencil.stencil_test_enable ||
                is_dirty) {
                cmdbuf.setStencilTestEnableEXT(depth_stencil.stencil_test_enable);
            }

            if (depth_stencil.stencil_fail_op != current_depth_stencil.stencil_fail_op ||
                depth_stencil.stencil_pass_op != current_depth_stencil.stencil_pass_op ||
                depth_stencil.stencil_depth_fail_op !=
                    current_depth_stencil.stencil_depth_fail_op ||
                depth_stencil.stencil_compare_op != current_depth_stencil.stencil_compare_op ||
                is_dirty) {
                cmdbuf.setStencilOpEXT(vk::StencilFaceFlagBits::eFrontAndBack,
                                       PicaToVK::StencilOp(depth_stencil.stencil_fail_op),
                                       PicaToVK::StencilOp(depth_stencil.stencil_pass_op),
                                       PicaToVK::StencilOp(depth_stencil.stencil_depth_fail_op),
                                       PicaToVK::CompareFunc(depth_stencil.stencil_compare_op));
            }
        }

        // Claudhar: the selected pipeline is always built; there is nothing to wait for.
        if (pipeline_dirty) {
            cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline->Handle());
        }

        cmdbuf.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline_layout, 0,
                                  descriptor_sets, offsets);
    });

    current_info = info;
    current_pipeline = pipeline;
    scheduler.MarkStateNonDirty(StateFlags::Pipeline | StateFlags::DescriptorSets);
}

ExtraVSConfig PipelineCache::CalcExtraConfig(const PicaVSConfig& config) {
    auto res = ExtraVSConfig();

    // Enable the geometry-shader only if we are actually doing per-fragment lighting
    // and care about proper quaternions. Otherwise just use standard vertex+fragment shaders.
    // We also don't need the geometry shader if we have the barycentric extension.
    const bool use_geometry_shader = instance.UseGeometryShaders() &&
                                     !config.state.lighting_disable &&
                                     !instance.IsFragmentShaderBarycentricSupported();

    res.use_clip_planes = instance.IsShaderClipDistanceSupported();
    res.use_geometry_shader = use_geometry_shader;
    res.sanitize_mul = profile.enable_accurate_mul;
    res.separable_shader = true;
    res.load_flags.fill(AttribLoadFlags::Float);

    for (u32 i = 0; i < config.state.used_input_vertex_attributes; i++) {
        const auto& attr = config.state.input_vertex_attributes[i];
        const u32 location = attr.location;
        const Pica::PipelineRegs::VertexAttributeFormat type =
            static_cast<Pica::PipelineRegs::VertexAttributeFormat>(attr.type);
        const FormatTraits& traits = instance.GetTraits(type, attr.size);
        AttribLoadFlags& flags = res.load_flags[location];

        if (traits.needs_conversion) {
            flags = MakeAttribLoadFlag(type);
        }
        if (traits.needs_emulation) {
            flags |= AttribLoadFlags::ZeroW;
        }
    }

    return res;
}

bool PipelineCache::UseProgrammableVertexShader(const Pica::RegsInternal& regs,
                                                Pica::ShaderSetup& setup,
                                                const VertexLayout& layout) {

    auto res = curr_disk_cache->UseProgrammableVertexShader(regs, setup, layout);

    if (res.has_value()) {
        current_shaders[ProgramType::VS] = (*res).second;
        shader_hashes[ProgramType::VS] = (*res).first;
        return true;
    }

    return false;
}

void PipelineCache::UseTrivialVertexShader() {
    current_shaders[ProgramType::VS] = &trivial_vertex_shader;
    shader_hashes[ProgramType::VS] = 0;
}

bool PipelineCache::UseFixedGeometryShader(const Pica::RegsInternal& regs) {

    auto res = curr_disk_cache->UseFixedGeometryShader(regs);

    if (res.has_value()) {
        current_shaders[ProgramType::GS] = (*res).second;
        shader_hashes[ProgramType::GS] = (*res).first;
        return true;
    }

    return false;
}

void PipelineCache::UseTrivialGeometryShader() {
    current_shaders[ProgramType::GS] = nullptr;
    shader_hashes[ProgramType::GS] = 0;
}

void PipelineCache::UseFragmentShader(const Pica::RegsInternal& regs,
                                      const Pica::Shader::UserConfig& user) {
    // Claudhar: the configuration is kept for the ubershader as well.
    fs_config.emplace(regs);
    fs_user = user;
    auto res = curr_disk_cache->UseFragmentShader(*fs_config, user);

    if (res.has_value()) {
        current_shaders[ProgramType::FS] = (*res).second;
        shader_hashes[ProgramType::FS] = (*res).first;
    }
}

bool PipelineCache::IsCacheValid(std::span<const u8> data) const {
    if (data.size() < sizeof(vk::PipelineCacheHeaderVersionOne)) {
        LOG_ERROR(Render_Vulkan, "Pipeline cache failed validation: Invalid header");
        return false;
    }

    vk::PipelineCacheHeaderVersionOne header;
    std::memcpy(&header, data.data(), sizeof(header));
    if (header.headerSize < sizeof(header)) {
        LOG_ERROR(Render_Vulkan, "Pipeline cache failed validation: Invalid header length");
        return false;
    }

    if (header.headerVersion != vk::PipelineCacheHeaderVersion::eOne) {
        LOG_ERROR(Render_Vulkan, "Pipeline cache failed validation: Invalid header version");
        return false;
    }

    if (u32 vendor_id = instance.GetVendorID(); header.vendorID != vendor_id) {
        LOG_ERROR(
            Render_Vulkan,
            "Pipeline cache failed validation: Incorrect vendor ID (file: {:#X}, device: {:#X})",
            header.vendorID, vendor_id);
        return false;
    }

    if (u32 device_id = instance.GetDeviceID(); header.deviceID != device_id) {
        LOG_ERROR(
            Render_Vulkan,
            "Pipeline cache failed validation: Incorrect device ID (file: {:#X}, device: {:#X})",
            header.deviceID, device_id);
        return false;
    }

    if (header.pipelineCacheUUID != instance.GetPipelineCacheUUID()) {
        LOG_ERROR(Render_Vulkan, "Pipeline cache failed validation: Incorrect UUID");
        return false;
    }

    return true;
}

bool PipelineCache::EnsureDirectories() const {
    const auto create_dir = [](const std::string& dir) {
        if (!FileUtil::CreateDir(dir)) {
            LOG_ERROR(Render_Vulkan, "Failed to create directory={}", dir);
            return false;
        }

        return true;
    };

    return create_dir(FileUtil::GetUserPath(FileUtil::UserPath::ShaderDir)) &&
           create_dir(GetVulkanDir()) && create_dir(GetPipelineCacheDir()) &&
           create_dir(GetTransferableDir());
}

std::string PipelineCache::GetVulkanDir() const {
    return FileUtil::GetUserPath(FileUtil::UserPath::ShaderDir) + "vulkan" + DIR_SEP;
}

std::string PipelineCache::GetPipelineCacheDir() const {
    return GetVulkanDir() + "pipeline" + DIR_SEP;
}

std::string PipelineCache::GetTransferableDir() const {
    return GetVulkanDir() + DIR_SEP + "transferable";
}

} // namespace Vulkan
