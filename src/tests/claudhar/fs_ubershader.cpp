// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Compiles every fragment ubershader variant to SPIR-V with glslang, as the Vulkan renderer
// does before play, for the Thor's two drivers' profiles: Qualcomm's (no barycentric
// extension, so normal quaternions come from a geometry shader) and Turnip's (barycentrics).
// A change to the ubershader source that breaks a variant fails here, not on a device. What
// the variants draw is compared with the specialized shaders by the device probe.

#include <catch2/catch_test_macros.hpp>
#include "claudhar/shading/fs_ubershader.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/shader/generator/profile.h"

TEST_CASE("Every ubershader variant compiles", "[claudhar][fs_ubershader]") {
    using Claudhar::Shading::UberKey;
    for (const bool barycentric : {false, true}) {
        const Pica::Shader::Profile profile{
            .has_separable_shaders = true,
            .has_clip_planes = true,
            .has_geometry_shader = !barycentric,
            .has_custom_border_color = true,
            .has_fragment_shader_barycentric = barycentric,
            .has_logic_op = true,
            .is_vulkan = true,
        };
        for (u32 i = 0; i < UberKey::NUM_VARIANTS; ++i) {
            const std::string source =
                Claudhar::Shading::GenerateFragmentUbershader(UberKey::FromIndex(i), profile);
            INFO("variant " << i << (barycentric ? ", barycentrics" : ""));
            CHECK_FALSE(
                Vulkan::CompileGLSL(source, vk::ShaderStageFlagBits::eFragment).empty());
        }
    }
}
