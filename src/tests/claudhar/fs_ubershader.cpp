// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Compiles every fragment ubershader variant to SPIR-V with glslang, as the Vulkan renderer
// does before play, for each profile that changes its source: with and without the
// barycentric extension (neither of the Thor's drivers has it) and following Azahar's
// SPIR-V generator (the default) or its GLSL one. A change to the ubershader source that
// breaks a variant fails here, not on a device. What the variants draw is compared with
// the specialized shaders by the device probe.
//
// With CLAUDHAR_UBERSHADER_DUMP set to a folder, each variant's source and SPIR-V are also
// written there, with the vertex shader of vertices the CPU computed and a manifest, for
// tools/claudhar/pipeline_cost to measure on a device what the pipelines the renderer
// prepares cost its driver.

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <catch2/catch_test_macros.hpp>
#include <fmt/format.h>
#include "claudhar/shading/fs_ubershader.h"
#include "common/hash.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/shader/generator/glsl_shader_gen.h"
#include "video_core/shader/generator/profile.h"

TEST_CASE("Every ubershader variant compiles", "[claudhar][fs_ubershader]") {
    using Claudhar::Shading::UberKey;
    const char* const dump = std::getenv("CLAUDHAR_UBERSHADER_DUMP");
    const auto write = [dump](const std::string& name, const char* data, std::size_t size) {
        std::ofstream{fmt::format("{}/{}", dump, name), std::ios::binary}.write(
            data, static_cast<std::streamsize>(size));
    };
    std::string manifest;
    if (dump) {
        // The vertex shader and layout of RasterizerVulkan::MakeSoftwareVertexLayout.
        const std::string source =
            Pica::Shader::Generator::GLSL::GenerateTrivialVertexShader(true, true);
        const std::vector<u32> spirv =
            Vulkan::CompileGLSL(source, vk::ShaderStageFlagBits::eVertex);
        write("trivial.vert", source.data(), source.size());
        write("trivial.vert.spv", reinterpret_cast<const char*>(spirv.data()),
              spirv.size() * sizeof(u32));
    }
    for (const u32 kind : {0u, 1u, 2u, 3u}) {
        const bool barycentric = kind & 1;
        const bool glsl = kind & 2;
        // The Thor's profile on both of its drivers when both are false.
        const Pica::Shader::Profile profile{
            .has_separable_shaders = true,
            .has_clip_planes = true,
            .has_fragment_shader_barycentric = barycentric,
            .has_logic_op = true,
            .vk_disable_spirv_optimizer = true,
            .vk_use_spirv_generator = !glsl,
            .is_vulkan = true,
        };
        const std::string name =
            fmt::format("{}{}", glsl ? "_glsl" : "", barycentric ? "_barycentric" : "");
        u64 sources_hash = 0;
        for (u32 i = 0; i < UberKey::NUM_VARIANTS; ++i) {
            const UberKey key = UberKey::FromIndex(i);
            const std::string source = Claudhar::Shading::GenerateFragmentUbershader(key, profile);
            INFO("variant " << i << name);
            const std::vector<u32> spirv =
                Vulkan::CompileGLSL(source, vk::ShaderStageFlagBits::eFragment);
            CHECK_FALSE(spirv.empty());
            if (!key.custom_normal) {
                sources_hash = Common::HashCombine(
                    sources_hash, Common::ComputeHash64(source.data(), source.size()));
            }
            if (dump) {
                const std::string file = fmt::format("uber{}_{:02}", name, i);
                write(file + ".frag", source.data(), source.size());
                write(file + ".spv", reinterpret_cast<const char*>(spirv.data()),
                      spirv.size() * sizeof(u32));
                manifest += fmt::format(
                    "{0} vs=trivial.vert.spv fs={0}.spv attr=0:f4:0:0 attr=1:f4:0:16 "
                    "attr=2:f2:0:32 attr=3:f2:0:40 attr=4:f2:0:48 attr=5:f1:0:56 attr=6:f4:0:60 "
                    "attr=7:f3:0:76 bind=0:88:0\n",
                    file);
            }
        }
        if (dump) {
            // The renderer puts this hash in the name of its ubershader pipeline cache file
            // (PipelineCache::PrepareUbershaders, custom textures off), so a dump can be
            // matched with what a device compiled.
            std::printf("ubershader sources%s: %016llX\n", name.c_str(),
                        static_cast<unsigned long long>(sources_hash));
        }
    }
    if (dump) {
        write("manifest.txt", manifest.data(), manifest.size());
    }
}
