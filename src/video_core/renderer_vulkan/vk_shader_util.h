// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <span>

#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

/**
 * @brief Creates a vulkan shader module from GLSL by converting it to SPIR-V using glslang.
 * @param code The string containing GLSL code.
 * @param stage The pipeline stage the shader will be used in.
 */
std::vector<u32> CompileGLSL(std::string_view code, vk::ShaderStageFlagBits stage,
                             std::string_view premable = "");

/// Claudhar: whether CompileGLSL inlines a vertex shader's functions before the driver sees
/// it. Qualcomm's driver needs it: a pipeline whose vertex shader keeps a function costs it
/// 24 MiB (docs/analysis/2026-12-09_driver_memory.md). Sonic & All-Stars Racing on Turnip
/// v27 ran about 10% slower once it came in (docs/device_logs/2026-12-10_sonic_turnip_bisect.md),
/// so the renderer turns it off for other drivers unless the setting says otherwise
/// (Settings::values.inline_vertex_shaders). Called by the renderer before it compiles
/// shaders; any thread may compile meanwhile.
void SetInlineVertexShaders(bool on);

/**
 * @brief Creates a vulkan shader module from SPIR-V bytecode.
 * @param code The SPIR-V bytecode data.
 * @param device The vulkan device handle
 */
vk::ShaderModule CompileSPV(std::span<const u32> code, vk::Device device);

vk::ShaderModule Compile(std::string_view code, vk::ShaderStageFlagBits stage, vk::Device device,
                         std::string_view premable = "");

} // namespace Vulkan
