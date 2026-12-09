// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// claudhar-vs-dump: regenerates a game's vertex shaders with this build's generator. It
// reads the vertex programs and configurations that
// tools/claudhar/pipeline_cost/extract_cache.py copied out of a title's shader cache
// (vsprog_<id>.bin and vscfg_<id>.bin, the cache's own entries), builds each shader as
// ShaderDiskCache does for a cache another build wrote, and writes its source and SPIR-V
// in place of the cached SPIR-V of the same id (vs_<id>.vert and vs_<id>.spv). The
// folder's manifest then measures on a device, with claudhar-pipeline-cost, what this
// build's shaders cost that device's driver. A change to the generator can so be judged
// on a game's real programs without an emulator build.
//
// What a device offers changes the shaders, so it is given as options:
//   --scaled        the device has scaled vertex formats, so byte and short attributes
//                   arrive as floats; without it they arrive as integers and the shader
//                   converts them, as on the Thor's Qualcomm driver
//   --no-rgb        three-component integer attributes arrive in a four-component format
//   --accurate-mul  the title runs with accurate multiplication
//   --bools HEX     the uniform bools of the draws, bit 0 the first; only those the program's
//                   jumps test are used. A configuration written by a build that decides
//                   those jumps while it writes the shader holds them itself; this replaces
//                   them, and stands in for them in a cache that an older build wrote
// One thread; no Vulkan device.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#include <fmt/format.h>
#include "common/common_types.h"
#include "video_core/pica/regs_pipeline.h"
#include "video_core/pica/shader_setup.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/shader/generator/glsl_shader_gen.h"
#include "video_core/shader/generator/shader_gen.h"

namespace {

using Pica::Shader::Generator::AttribLoadFlags;

/// ShaderDiskCache::VSProgramEntry, which is private to that class.
struct ProgramEntry {
    u64 version;
    u32 program_len;
    u32 swizzle_len;
    Pica::ProgramCode program_code;
    Pica::SwizzleData swizzle_code;
};
static_assert(sizeof(ProgramEntry) == 32784);

/// ShaderDiskCache::VSConfigEntry.
struct ConfigEntry {
    u64 version;
    u64 program_entry_id;
    u64 spirv_entry_id;
    Pica::Shader::Generator::PicaVSConfig vs_config;
};
static_assert(sizeof(ConfigEntry) == 216);

/// Reads a file of exactly sizeof(T) bytes into `out`; false when it is missing or another size.
template <typename T>
bool ReadEntry(const std::filesystem::path& path, T& out) {
    std::ifstream file{path, std::ios::binary | std::ios::ate};
    if (!file || file.tellg() != static_cast<std::streamoff>(sizeof(T))) {
        return false;
    }
    file.seekg(0);
    file.read(reinterpret_cast<char*>(&out), sizeof(T));
    return file.good();
}

/// Writes a file, replacing what is there.
void WriteFile(const std::filesystem::path& path, const void* data, std::size_t size) {
    std::ofstream{path, std::ios::binary}.write(static_cast<const char*>(data),
                                                static_cast<std::streamsize>(size));
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path folder;
    bool scaled = false;
    bool rgb = true;
    bool accurate_mul = false;
    bool set_bools = false;
    u32 bools = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--bools" && i + 1 < argc) {
            set_bools = true;
            bools = static_cast<u32>(std::strtoul(argv[++i], nullptr, 16));
        } else if (arg == "--scaled") {
            scaled = true;
        } else if (arg == "--no-rgb") {
            rgb = false;
        } else if (arg == "--accurate-mul") {
            accurate_mul = true;
        } else if (arg[0] != '-' && folder.empty()) {
            folder = arg;
        } else {
            folder.clear();
            break;
        }
    }
    if (folder.empty()) {
        std::fprintf(stderr,
                     "usage: %s [--scaled] [--no-rgb] [--accurate-mul] [--bools HEX] FOLDER\n",
                     argv[0]);
        return 2;
    }

    u32 written = 0;
    u32 failed = 0;
    u32 jump_bool_masks = 0; // every bool that a jump of one of the title's programs tests
    auto program = std::make_unique<ProgramEntry>();
    for (const auto& file : std::filesystem::directory_iterator{folder}) {
        const std::string name = file.path().filename().string();
        if (!name.starts_with("vscfg_") || !name.ends_with(".bin")) {
            continue;
        }
        ConfigEntry entry;
        if (!ReadEntry(file.path(), entry) ||
            !ReadEntry(folder / fmt::format("vsprog_{:016x}.bin", entry.program_entry_id),
                       *program)) {
            std::fprintf(stderr, "%s: the entry or its program cannot be read\n", name.c_str());
            ++failed;
            continue;
        }
        // As ShaderDiskCache::InitVSCache prepares a stored program.
        auto setup = std::make_unique<Pica::ShaderSetup>();
        setup->UpdateProgramCode(program->program_code, program->program_len);
        setup->UpdateSwizzleData(program->swizzle_code, program->swizzle_len);
        setup->DoProgramCodeFixup();
        jump_bool_masks |= setup->GetJumpBoolMask();
        if (set_bools) {
            entry.vs_config.state.jump_bools = static_cast<u16>(bools & setup->GetJumpBoolMask());
        }

        // As PipelineCache::CalcExtraConfig, for a device without geometry shaders in use.
        Pica::Shader::Generator::ExtraVSConfig extra{};
        extra.use_clip_planes = true;
        extra.sanitize_mul = accurate_mul;
        extra.separable_shader = true;
        extra.load_flags.fill(AttribLoadFlags::Float);
        const auto& state = entry.vs_config.state;
        for (u32 i = 0; i < state.used_input_vertex_attributes; ++i) {
            const auto& attribute = state.input_vertex_attributes[i];
            const auto type =
                static_cast<Pica::PipelineRegs::VertexAttributeFormat>(attribute.type);
            if (type == Pica::PipelineRegs::VertexAttributeFormat::FLOAT) {
                continue;
            }
            AttribLoadFlags& flags = extra.load_flags[attribute.location];
            if (!scaled) {
                flags = type == Pica::PipelineRegs::VertexAttributeFormat::UBYTE
                            ? AttribLoadFlags::Uint
                            : AttribLoadFlags::Sint;
            }
            if (!rgb && attribute.size == 3) {
                flags |= AttribLoadFlags::ZeroW;
            }
        }

        const std::string source =
            Pica::Shader::Generator::GLSL::GenerateVertexShader(*setup, entry.vs_config, extra);
        const std::vector<u32> spirv =
            source.empty() ? std::vector<u32>{}
                           : Vulkan::CompileGLSL(source, vk::ShaderStageFlagBits::eVertex);
        if (spirv.empty()) {
            std::fprintf(stderr, "%s: the shader was not generated or did not compile\n",
                         name.c_str());
            ++failed;
            continue;
        }
        const std::string out = fmt::format("vs_{:016x}", entry.spirv_entry_id);
        WriteFile(folder / (out + ".vert"), source.data(), source.size());
        WriteFile(folder / (out + ".spv"), spirv.data(), spirv.size() * sizeof(u32));
        ++written;
    }
    std::printf("%u vertex shaders regenerated, %u failed; uniform bools their jumps test: %04x\n",
                written, failed, jump_bool_masks);
    return failed == 0 && written != 0 ? 0 : 1;
}
