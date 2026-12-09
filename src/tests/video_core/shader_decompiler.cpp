// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of how the GLSL vertex shader decompiler lays out a subroutine's jumps. When every
// jump goes forward, the labels must be laid out as stretches that follow one another, with
// no endless loop and no switch (Qualcomm's driver hung the GPU on the loop form in Luigi's
// Mansion: Dark Moon); a backward jump keeps Azahar's loop and switch. Each generated shader
// is also compiled to SPIR-V with glslang, as the Vulkan renderer does, so that a brace left
// open or closed twice fails here and not on a device. What the shaders compute is checked
// on hardware, by the games that use them.

#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <nihstro/shader_bytecode.h>
#include "video_core/pica/shader_setup.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/shader/generator/glsl_shader_decompiler.h"
#include "video_core/shader/generator/glsl_shader_gen.h"
#include "video_core/shader/generator/shader_gen.h"

namespace {

using nihstro::Instruction;
using nihstro::OpCode;

/// A flow-control instruction: jumps and IFs to dest, with count instructions for an IF's
/// else part, testing bool uniform 0 (JMPU, IFU) or the condition codes (JMPC).
u32 Flow(OpCode::Id opcode, u32 dest, u32 count = 0) {
    Instruction instr{};
    instr.hex = 0;
    instr.opcode.Assign(opcode);
    instr.flow_control.dest_offset.Assign(dest);
    instr.flow_control.num_instructions.Assign(count);
    instr.flow_control.refx.Assign(1);
    return instr.hex;
}

/// An instruction with no operands, such as NOP or END.
u32 Plain(OpCode::Id opcode) {
    Instruction instr{};
    instr.hex = 0;
    instr.opcode.Assign(opcode);
    return instr.hex;
}

/// Decompiles the program's main routine alone, with registers named after their numbers.
std::string Decompile(const std::vector<u32>& code) {
    Pica::ProgramCode program{};
    std::copy(code.begin(), code.end(), program.begin());
    const Pica::SwizzleData swizzle{};
    const auto reg = [](u32 index) { return "r" + std::to_string(index); };
    return Pica::Shader::Generator::GLSL::DecompileProgram(program, swizzle, 0, reg, reg, false);
}

/// Generates the whole vertex shader as the Vulkan renderer does and compiles it to SPIR-V;
/// returns the SPIR-V, empty if glslang refused the shader.
std::vector<u32> GenerateAndCompile(const std::vector<u32>& code) {
    Pica::ShaderSetup setup;
    Pica::ProgramCode program{};
    std::copy(code.begin(), code.end(), program.begin());
    setup.UpdateProgramCode(program);
    setup.UpdateSwizzleData(Pica::SwizzleData{});

    Pica::Shader::Generator::PicaVSConfig config{};
    config.state.num_outputs = 1;
    config.state.output_map.fill(16);
    config.state.output_map[0] = 0;
    // As the Vulkan renderer sets it (PipelineCache::CalcExtraConfig) on a device with clip
    // distances and without a geometry shader.
    Pica::Shader::Generator::ExtraVSConfig extra{};
    extra.use_clip_planes = 1;
    extra.separable_shader = 1;
    extra.load_flags.fill(Pica::Shader::Generator::AttribLoadFlags::Float);

    const std::string glsl =
        Pica::Shader::Generator::GLSL::GenerateVertexShader(setup, config, extra);
    REQUIRE_FALSE(glsl.empty());
    return Vulkan::CompileGLSL(glsl, vk::ShaderStageFlagBits::eVertex);
}

} // Anonymous namespace

TEST_CASE("Forward jumps are laid out without a loop", "[video_core][shader_decompiler]") {
    // 0: JMPU to 3; 1-2: skipped when it is taken; 3: JMPC to 5; 4: NOP; 5: END.
    const std::vector<u32> code = {
        Flow(OpCode::Id::JMPU, 3), Plain(OpCode::Id::NOP), Plain(OpCode::Id::NOP),
        Flow(OpCode::Id::JMPC, 5), Plain(OpCode::Id::NOP), Plain(OpCode::Id::END),
    };
    const std::string glsl = Decompile(code);
    REQUIRE_FALSE(glsl.empty());
    CHECK(glsl.find("while (true)") == std::string::npos);
    CHECK(glsl.find("switch (jmp_to)") == std::string::npos);
    CHECK(glsl.find("if (jmp_to <= 3u)") != std::string::npos);
    CHECK(glsl.find("if (jmp_to <= 5u)") != std::string::npos);
    // What follows a jump in its stretch runs only if the jump was not taken.
    CHECK(glsl.find("if (jmp_to == 0u)") != std::string::npos);
    CHECK_FALSE(GenerateAndCompile(code).empty());
}

TEST_CASE("A backward jump keeps the loop and switch", "[video_core][shader_decompiler]") {
    // 0: NOP; 1: JMPC back to 0; 2: END.
    const std::vector<u32> code = {
        Plain(OpCode::Id::NOP),
        Flow(OpCode::Id::JMPC, 0),
        Plain(OpCode::Id::END),
    };
    const std::string glsl = Decompile(code);
    REQUIRE_FALSE(glsl.empty());
    CHECK(glsl.find("while (true)") != std::string::npos);
    CHECK(glsl.find("switch (jmp_to)") != std::string::npos);
    CHECK_FALSE(GenerateAndCompile(code).empty());
}

TEST_CASE("A jump past an IF block and into its else part", "[video_core][shader_decompiler]") {
    // 0: JMPC to 4, the else part of the IF at 1; 1: IFU, then 2-3, else 4; 5: END. The
    // label at 4 lies inside the IF block, the case of a label inside a block.
    const std::vector<u32> code = {
        Flow(OpCode::Id::JMPC, 4), Flow(OpCode::Id::IFU, 4, 1), Plain(OpCode::Id::NOP),
        Plain(OpCode::Id::NOP),    Plain(OpCode::Id::NOP),      Plain(OpCode::Id::END),
    };
    const std::string glsl = Decompile(code);
    REQUIRE_FALSE(glsl.empty());
    CHECK(glsl.find("while (true)") == std::string::npos);
    CHECK_FALSE(GenerateAndCompile(code).empty());
}
