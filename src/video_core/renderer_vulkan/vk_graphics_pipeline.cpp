// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#include <atomic>
#include <boost/container/static_vector.hpp>
#include <fmt/format.h>

#include "claudhar/shading/draw_ledger.h"
#include "common/alignment.h"
#include "common/hash.h"
#include "common/microprofile.h"
#include "video_core/renderer_vulkan/pica_to_vk.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_render_manager.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

// Claudhar: defined below, with GraphicsPipeline::Statistics.
std::string PipelineStatistics(vk::Device device, vk::Pipeline pipeline);

MICROPROFILE_DEFINE(Vulkan_Pipeline, "Vulkan", "Pipeline Building", MP_RGB(0, 192, 32));

vk::ShaderStageFlagBits MakeShaderStage(std::size_t index) {
    switch (index) {
    case 0:
        return vk::ShaderStageFlagBits::eVertex;
    case 1:
        return vk::ShaderStageFlagBits::eFragment;
    case 2:
        return vk::ShaderStageFlagBits::eGeometry;
    default:
        LOG_CRITICAL(Render_Vulkan, "Invalid shader stage index!");
        UNREACHABLE();
    }
    return vk::ShaderStageFlagBits::eVertex;
}

u64 StaticPipelineInfo::OptimizedHash(const Instance& instance) const {
    u64 info_hash = Common::HashCombine(
        shader_ids[0], shader_ids[1], shader_ids[2], Common::ComputeStructHash64(vertex_layout),
        Common::ComputeStructHash64(attachments), Common::ComputeStructHash64(blending));

    if (!instance.IsExtendedDynamicStateSupported()) {
        info_hash = Common::HashCombine(info_hash, Common::ComputeStructHash64(rasterization),
                                        Common::ComputeStructHash64(depth_stencil));
    }

    return info_hash;
}

u16 PipelineInfo::GetFinalColorWriteMask(const Instance& instance) {
    u16 color_write_mask = state.blending.color_write_mask;
    const bool is_logic_op_emulated =
        instance.NeedsLogicOpEmulation() && !state.blending.blend_enable;
    const bool is_logic_op_noop = state.blending.logic_op == Pica::FramebufferRegs::LogicOp::NoOp;
    if (is_logic_op_emulated && is_logic_op_noop) {
        // Color output is disabled by logic operation. We use color write mask to skip
        // color but allow depth write.
        color_write_mask = 0;
    }
    return color_write_mask;
}

Shader::Shader(const Instance& instance) : device{instance.GetDevice()} {}

Shader::Shader(const Instance& instance, vk::ShaderStageFlagBits stage, std::string code)
    : Shader{instance} {
    module = Compile(code, stage, instance.GetDevice());
    MarkDone();
}

Shader::~Shader() {
    if (device && module) {
        device.destroyShaderModule(module);
    }
}

GraphicsPipeline::GraphicsPipeline(const Instance& instance_, RenderManager& renderpass_cache_,
                                   const PipelineInfo& info_, vk::PipelineCache pipeline_cache_,
                                   vk::PipelineLayout layout_, std::array<Shader*, 3> stages_,
                                   Common::ThreadWorker* worker_)
    : instance{instance_}, renderpass_cache{renderpass_cache_}, worker{worker_},
      pipeline_layout{layout_}, pipeline_cache{pipeline_cache_}, info{info_}, stages{stages_} {}

GraphicsPipeline::~GraphicsPipeline() = default;

// Claudhar: replaces TryBuild; see the header.
bool GraphicsPipeline::TryBuildCached() {
    // A queued build owns the pipeline until it finishes. Claudhar: and once the driver has
    // turned the pipeline down, asking again only costs the emulation thread another lookup.
    if (is_pending || driver_cache_missed) {
        return false;
    }
    const bool shaders_pending = std::any_of(
        stages.begin(), stages.end(), [](Shader* shader) { return shader && !shader->IsDone(); });
    if (shaders_pending || !instance.IsPipelineCreationCacheControlSupported()) {
        return false;
    }
    // Ask the driver if it can give us the pipeline without compiling.
    driver_cache_missed = !Build(true);
    return !driver_cache_missed;
}

// Claudhar: replaces TryBuild; see the header. The worker waits for the shaders itself.
// Claudhar: the build is timed for the builds line (0.0.10-alpha): nothing logged how long a
// background build takes, and a draw uses the ubershader for as long as its specialized
// pipeline is pending. One clock read here, once per pipeline, and two on the worker thread,
// or three when it had to wait for a shader module.
void GraphicsPipeline::BuildInBackground(Claudhar::Shading::BuildTimes& builds) {
    if (is_pending) {
        return;
    }
    is_pending = true;
    const auto queued = builds.Queue();
    worker->QueueWork([this, &builds, queued] {
        using Clock = Claudhar::Shading::BuildTimes::Clock;
        const auto taken = Clock::now();
        // Build waits for the shader modules itself. Waiting for them here first changes
        // nothing in what the worker does and lets the time be split into waiting behind the
        // shader workers and the driver creating the pipeline, which need different cures.
        bool waited = false;
        for (Shader* const shader : stages) {
            if (shader && !shader->IsDone()) {
                shader->WaitDone();
                waited = true;
            }
        }
        const auto ready = waited ? Clock::now() : taken;
        Build();
        builds.Finish(queued, taken, ready, Clock::now());
    });
}

bool GraphicsPipeline::Build(bool fail_on_compile_required, bool capture_statistics) {
    MICROPROFILE_SCOPE(Vulkan_Pipeline);

    const u32 stride_alignment = instance.GetMinVertexStrideAlignment();
    std::array<vk::VertexInputBindingDescription, MAX_VERTEX_BINDINGS> bindings;
    for (u32 i = 0; i < info.state.vertex_layout.binding_count; i++) {
        const auto& binding = info.state.vertex_layout.bindings[i];
        bindings[i] = vk::VertexInputBindingDescription{
            .binding = binding.binding,
            .stride = Common::AlignUp(binding.byte_count.Value(), stride_alignment),
            .inputRate = binding.fixed.Value() ? vk::VertexInputRate::eInstance
                                               : vk::VertexInputRate::eVertex,
        };
    }

    std::array<vk::VertexInputAttributeDescription, MAX_VERTEX_ATTRIBUTES> attributes;
    for (u32 i = 0; i < info.state.vertex_layout.attribute_count; i++) {
        const auto& attr = info.state.vertex_layout.attributes[i];
        const FormatTraits& traits = instance.GetTraits(attr.type, attr.size);
        attributes[i] = vk::VertexInputAttributeDescription{
            .location = attr.location,
            .binding = attr.binding,
            .format = traits.native,
            .offset = attr.offset,
        };

        // At the end there's always the fixed binding which takes up
        // at least 16 bytes so we should always be able to alias.
        if (traits.needs_emulation) {
            const FormatTraits& comp_four_traits = instance.GetTraits(attr.type, 4);
            attributes[i].format = comp_four_traits.native;
        }
    }

    const vk::PipelineVertexInputStateCreateInfo vertex_input_info = {
        .vertexBindingDescriptionCount = info.state.vertex_layout.binding_count,
        .pVertexBindingDescriptions = bindings.data(),
        .vertexAttributeDescriptionCount = info.state.vertex_layout.attribute_count,
        .pVertexAttributeDescriptions = attributes.data(),
    };

    const vk::PipelineInputAssemblyStateCreateInfo input_assembly = {
        .topology = PicaToVK::PrimitiveTopology(info.state.rasterization.topology),
        .primitiveRestartEnable = false,
    };

    const vk::PipelineRasterizationStateCreateInfo raster_state = {
        .depthClampEnable = false,
        .rasterizerDiscardEnable = false,
        .cullMode = PicaToVK::CullMode(info.state.rasterization.cull_mode,
                                       info.state.rasterization.flip_viewport),
        .frontFace = PicaToVK::FrontFace(info.state.rasterization.cull_mode),
        .depthBiasEnable = false,
        .lineWidth = 1.0f,
    };

    const vk::PipelineMultisampleStateCreateInfo multisampling = {
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
        .sampleShadingEnable = false,
    };

    const vk::PipelineColorBlendAttachmentState colorblend_attachment = {
        .blendEnable = info.state.blending.blend_enable,
        .srcColorBlendFactor = PicaToVK::BlendFunc(info.state.blending.src_color_blend_factor),
        .dstColorBlendFactor = PicaToVK::BlendFunc(info.state.blending.dst_color_blend_factor),
        .colorBlendOp = PicaToVK::BlendEquation(info.state.blending.color_blend_eq),
        .srcAlphaBlendFactor = PicaToVK::BlendFunc(info.state.blending.src_alpha_blend_factor),
        .dstAlphaBlendFactor = PicaToVK::BlendFunc(info.state.blending.dst_alpha_blend_factor),
        .alphaBlendOp = PicaToVK::BlendEquation(info.state.blending.alpha_blend_eq),
        .colorWriteMask =
            static_cast<vk::ColorComponentFlags>(info.GetFinalColorWriteMask(instance)),
    };

    const vk::PipelineColorBlendStateCreateInfo color_blending = {
        .logicOpEnable = !info.state.blending.blend_enable && !instance.NeedsLogicOpEmulation(),
        .logicOp = PicaToVK::LogicOp(info.state.blending.logic_op),
        .attachmentCount = 1,
        .pAttachments = &colorblend_attachment,
        .blendConstants = std::array{1.0f, 1.0f, 1.0f, 1.0f},
    };

    const vk::Viewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = 1.0f,
        .height = 1.0f,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };

    const vk::Rect2D scissor = {
        .offset = {0, 0},
        .extent = {1, 1},
    };

    const vk::PipelineViewportStateCreateInfo viewport_info = {
        .viewportCount = 1,
        .pViewports = &viewport,
        .scissorCount = 1,
        .pScissors = &scissor,
    };

    boost::container::static_vector<vk::DynamicState, 14> dynamic_states = {
        vk::DynamicState::eViewport,           vk::DynamicState::eScissor,
        vk::DynamicState::eStencilCompareMask, vk::DynamicState::eStencilWriteMask,
        vk::DynamicState::eStencilReference,   vk::DynamicState::eBlendConstants,
    };

    if (instance.IsExtendedDynamicStateSupported()) {
        constexpr std::array extended = {
            vk::DynamicState::eCullModeEXT,        vk::DynamicState::eDepthCompareOpEXT,
            vk::DynamicState::eDepthTestEnableEXT, vk::DynamicState::eDepthWriteEnableEXT,
            vk::DynamicState::eFrontFaceEXT,       vk::DynamicState::ePrimitiveTopologyEXT,
            vk::DynamicState::eStencilOpEXT,       vk::DynamicState::eStencilTestEnableEXT,
        };
        dynamic_states.insert(dynamic_states.end(), extended.begin(), extended.end());
    }

    const vk::PipelineDynamicStateCreateInfo dynamic_info = {
        .dynamicStateCount = static_cast<u32>(dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };

    const vk::StencilOpState stencil_op_state = {
        .failOp = PicaToVK::StencilOp(info.state.depth_stencil.stencil_fail_op),
        .passOp = PicaToVK::StencilOp(info.state.depth_stencil.stencil_pass_op),
        .depthFailOp = PicaToVK::StencilOp(info.state.depth_stencil.stencil_depth_fail_op),
        .compareOp = PicaToVK::CompareFunc(info.state.depth_stencil.stencil_compare_op),
    };

    const vk::PipelineDepthStencilStateCreateInfo depth_info = {
        .depthTestEnable = static_cast<u32>(info.state.depth_stencil.depth_test_enable.Value()),
        .depthWriteEnable = static_cast<u32>(info.state.depth_stencil.depth_write_enable.Value()),
        .depthCompareOp = PicaToVK::CompareFunc(info.state.depth_stencil.depth_compare_op),
        .depthBoundsTestEnable = false,
        .stencilTestEnable = static_cast<u32>(info.state.depth_stencil.stencil_test_enable.Value()),
        .front = stencil_op_state,
        .back = stencil_op_state,
    };

    u32 shader_count = 0;
    std::array<vk::PipelineShaderStageCreateInfo, MAX_SHADER_STAGES> shader_stages;
    for (std::size_t i = 0; i < stages.size(); i++) {
        Shader* shader = stages[i];
        if (!shader) {
            continue;
        }

        shader->WaitDone();
        shader_stages[shader_count++] = vk::PipelineShaderStageCreateInfo{
            .stage = MakeShaderStage(i),
            .module = shader->Handle(),
            .pName = "main",
        };
    }

    vk::GraphicsPipelineCreateInfo pipeline_info = {
        .stageCount = shader_count,
        .pStages = shader_stages.data(),
        .pVertexInputState = &vertex_input_info,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_info,
        .pRasterizationState = &raster_state,
        .pMultisampleState = &multisampling,
        .pDepthStencilState = &depth_info,
        .pColorBlendState = &color_blending,
        .pDynamicState = &dynamic_info,
        .layout = pipeline_layout,
        .renderPass = renderpass_cache.GetRenderpass(info.state.attachments.color,
                                                     info.state.attachments.depth, false),
    };

    if (fail_on_compile_required) {
        pipeline_info.flags |= vk::PipelineCreateFlagBits::eFailOnPipelineCompileRequiredEXT;
    }
    if (capture_statistics) {
        pipeline_info.flags |= vk::PipelineCreateFlagBits::eCaptureStatisticsKHR;
    }

    auto result = instance.GetDevice().createGraphicsPipelineUnique(pipeline_cache, pipeline_info);
    if (result.result == vk::Result::eSuccess) {
        pipeline = std::move(result.value);
    } else if (result.result == vk::Result::eErrorPipelineCompileRequiredEXT) {
        return false;
    } else {
        UNREACHABLE_MSG("Graphics pipeline creation failed!");
    }

    // Claudhar: Qualcomm's driver sets aside a block of 24 MiB or more for a pipeline whose
    // shader runs out of the GPU's registers or keeps a function, which closed two games for
    // memory in 0.0.11 (docs/analysis/2026-12-09_driver_memory.md). The shaders are now written
    // so that none of the games measured does. Should a pipeline still hold 16 MiB or more, the
    // first few are compiled once more, without the cache and with statistics, on this (builder)
    // thread, and logged with their shaders, so that the log names the stage that needs the
    // memory and tools/claudhar/pipeline_cost can take it from there. Never on the emulation
    // thread's cache lookups (fail_on_compile_required), which must stay short.
    static std::atomic<u32> costly_logged{0};
    if (!capture_statistics && !fail_on_compile_required &&
        instance.IsPipelineExecutableInfoSupported()) {
        const u64 bytes = instance.DriverBytesOf(*pipeline);
        if (bytes >= (u64{16} << 20) && costly_logged.fetch_add(1) < 8) {
            pipeline_info.flags |= vk::PipelineCreateFlagBits::eCaptureStatisticsKHR;
            auto copy = instance.GetDevice().createGraphicsPipelineUnique({}, pipeline_info);
            if (copy.result == vk::Result::eSuccess) {
                LOG_INFO(Render_Vulkan,
                         "Claudhar: costly pipeline: {} KiB of driver memory; shaders {:016x} "
                         "{:016x} {:016x}; compiled to {}",
                         bytes >> 10, info.state.shader_ids[0], info.state.shader_ids[1],
                         info.state.shader_ids[2],
                         PipelineStatistics(instance.GetDevice(), *copy.value));
            }
        }
    }

    MarkDone();
    return true;
}

// Claudhar: see the header.
std::string GraphicsPipeline::Statistics() const {
    return PipelineStatistics(instance.GetDevice(), *pipeline);
}

// Claudhar: what the driver compiled `pipeline` to, for the log; it must have been created
// with eCaptureStatisticsKHR. Called a few times per session, so the allocations here do not
// matter. Any thread.
std::string PipelineStatistics(vk::Device device, vk::Pipeline pipeline) {
    std::string out;
    const auto executables = device.getPipelineExecutablePropertiesKHR({.pipeline = pipeline});
    for (u32 i = 0; i < executables.size(); ++i) {
        out += fmt::format("{}{}:", out.empty() ? "" : "; ", executables[i].name.data());
        const auto statistics =
            device.getPipelineExecutableStatisticsKHR({.pipeline = pipeline, .executableIndex = i});
        for (const auto& statistic : statistics) {
            std::string value;
            switch (statistic.format) {
            case vk::PipelineExecutableStatisticFormatKHR::eBool32:
                value = statistic.value.b32 ? "yes" : "no";
                break;
            case vk::PipelineExecutableStatisticFormatKHR::eInt64:
                value = std::to_string(statistic.value.i64);
                break;
            case vk::PipelineExecutableStatisticFormatKHR::eUint64:
                value = std::to_string(statistic.value.u64);
                break;
            case vk::PipelineExecutableStatisticFormatKHR::eFloat64:
                value = fmt::format("{:.2f}", statistic.value.f64);
                break;
            }
            out += fmt::format(" {} {},", statistic.name.data(), value);
        }
        if (out.ends_with(',')) {
            out.pop_back();
        }
    }
    return out;
}

} // namespace Vulkan
