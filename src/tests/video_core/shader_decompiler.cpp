// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of how the GLSL vertex shader decompiler writes a subroutine's jumps. A jump on a
// uniform bool is decided while the shader is written, from the bools' values, which are
// part of the shader's configuration: the code goes on after it or at its target, and
// nothing of the jump is left in the shader. A jump on the condition codes is left to the
// shader. When every jump goes forward, the labels must be laid out as stretches that follow
// one another, with no endless loop and no switch (Qualcomm's driver hung the GPU on the
// loop form in Luigi's Mansion: Dark Moon); a backward jump keeps Azahar's loop and switch.
// Each generated shader is also compiled to SPIR-V with glslang, as the Vulkan renderer
// does, so that a brace left open or closed twice fails here and not on a device. What the
// shaders compute is checked on hardware, by the games that use them.

#include <memory>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <nihstro/shader_bytecode.h>
#include "video_core/pica/regs_internal.h"
#include "video_core/pica/shader_setup.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/shader/generator/glsl_shader_decompiler.h"
#include "video_core/shader/generator/glsl_shader_gen.h"
#include "video_core/shader/generator/shader_gen.h"

namespace {

using nihstro::Instruction;
using nihstro::OpCode;

/// A flow-control instruction that tests the condition codes (JMPC, IFC): jumps and IFs to
/// dest, with count instructions for an IF's else part.
u32 Flow(OpCode::Id opcode, u32 dest, u32 count = 0) {
    Instruction instr{};
    instr.hex = 0;
    instr.opcode.Assign(opcode);
    instr.flow_control.dest_offset.Assign(dest);
    instr.flow_control.num_instructions.Assign(count);
    instr.flow_control.refx.Assign(1);
    return instr.hex;
}

/// A flow-control instruction that tests the uniform bool `id` (JMPU, IFU, CALLU). For a
/// JMPU an odd count makes it jump when the bool is clear instead of set; for a CALLU the
/// count is the length of the subroutine at dest.
u32 FlowBool(OpCode::Id opcode, u32 dest, u32 id, u32 count = 0) {
    Instruction instr{};
    instr.hex = 0;
    instr.opcode.Assign(opcode);
    instr.flow_control.dest_offset.Assign(dest);
    instr.flow_control.num_instructions.Assign(count);
    instr.flow_control.bool_uniform_id.Assign(id);
    return instr.hex;
}

/// An instruction with no operands, such as NOP or END.
u32 Plain(OpCode::Id opcode) {
    Instruction instr{};
    instr.hex = 0;
    instr.opcode.Assign(opcode);
    return instr.hex;
}

/// Decompiles the program's main routine alone, with registers named after their numbers,
/// for draws whose uniform bools are `bools`. Empty if the program cannot be decompiled.
std::string Decompile(const std::vector<u32>& code, u16 bools = 0) {
    Pica::ProgramCode program{};
    std::copy(code.begin(), code.end(), program.begin());
    const Pica::SwizzleData swizzle{};
    const auto reg = [](u32 index) { return "r" + std::to_string(index); };
    return Pica::Shader::Generator::GLSL::DecompileProgram(program, swizzle, 0, reg, reg, false,
                                                           bools);
}

/// Whether the shader holds the instruction at `offset`: the decompiler writes a comment
/// with the offset and the name before the code of every instruction it writes.
bool Holds(const std::string& glsl, u32 offset) {
    return glsl.find("// " + std::to_string(offset) + ": ") != std::string::npos;
}

/// Generates the whole vertex shader as the Vulkan renderer does, for draws whose uniform
/// bools are `bools`, and compiles it to SPIR-V; returns the SPIR-V, empty if glslang refused
/// the shader.
std::vector<u32> GenerateAndCompile(const std::vector<u32>& code, u16 bools = 0) {
    Pica::ShaderSetup setup;
    Pica::ProgramCode program{};
    std::copy(code.begin(), code.end(), program.begin());
    setup.UpdateProgramCode(program);
    setup.UpdateSwizzleData(Pica::SwizzleData{});

    Pica::Shader::Generator::PicaVSConfig config{};
    config.state.num_outputs = 1;
    config.state.output_map.fill(16);
    config.state.output_map[0] = 0;
    config.state.jump_bools = bools;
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
    // 0: JMPC to 3; 1-2: skipped when it is taken; 3: JMPC to 5; 4: NOP; 5: END.
    const std::vector<u32> code = {
        Flow(OpCode::Id::JMPC, 3), Plain(OpCode::Id::NOP), Plain(OpCode::Id::NOP),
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

TEST_CASE("A jump on a uniform bool is decided when the shader is written",
          "[video_core][shader_decompiler]") {
    // 0: JMPU on bool 14 to 3; 1-2: NOP; 3: NOP; 4: END.
    const std::vector<u32> code = {
        FlowBool(OpCode::Id::JMPU, 3, 14),
        Plain(OpCode::Id::NOP),
        Plain(OpCode::Id::NOP),
        Plain(OpCode::Id::NOP),
        Plain(OpCode::Id::END),
    };
    // The bool set: the jump is taken, so what it jumps over is not in the shader.
    const std::string taken = Decompile(code, 1 << 14);
    REQUIRE_FALSE(taken.empty());
    CHECK_FALSE(Holds(taken, 1));
    CHECK_FALSE(Holds(taken, 2));
    CHECK(Holds(taken, 3));
    CHECK(Holds(taken, 4));
    // The bool clear, whatever the others are: the code goes straight on.
    const std::string not_taken = Decompile(code, static_cast<u16>(~(1 << 14)));
    REQUIRE_FALSE(not_taken.empty());
    CHECK(Holds(not_taken, 1));
    CHECK(Holds(not_taken, 4));
    // Either way the shader has no label, no loop and no test of the bool.
    for (const std::string& glsl : {taken, not_taken}) {
        CHECK(glsl.find("jmp_to") == std::string::npos);
        CHECK(glsl.find("while (true)") == std::string::npos);
        CHECK(glsl.find("uniforms.b") == std::string::npos);
    }
    CHECK_FALSE(GenerateAndCompile(code, 1 << 14).empty());
    CHECK_FALSE(GenerateAndCompile(code, 0).empty());

    // An odd instruction count makes the jump the one for a clear bool.
    std::vector<u32> inverted = code;
    inverted[0] = FlowBool(OpCode::Id::JMPU, 3, 14, 1);
    CHECK_FALSE(Holds(Decompile(inverted, 0), 1));
    CHECK(Holds(Decompile(inverted, 1 << 14), 1));
}

TEST_CASE("Decided jumps may go backward and into a subroutine's middle",
          "[video_core][shader_decompiler]") {
    // The layout of Luigi's Mansion: Dark Moon in small: the program starts at 4, calls the
    // subroutine 0-2 and jumps back to the shared tail at 3. Bool 0 is the one always set.
    // 0: JMPU to 2, inside the subroutine; 1: NOP, jumped over; 2: NOP; 3: END;
    // 4: CALL 0-2; 5: JMPU to 3; 6: NOP, another program's start, never reached from here.
    const std::vector<u32> code = {
        FlowBool(OpCode::Id::JMPU, 2, 0),
        Plain(OpCode::Id::NOP),
        Plain(OpCode::Id::NOP),
        Plain(OpCode::Id::END),
        FlowBool(OpCode::Id::CALL, 0, 0, 3),
        FlowBool(OpCode::Id::JMPU, 3, 0),
        Plain(OpCode::Id::NOP),
    };
    Pica::ProgramCode program{};
    std::copy(code.begin(), code.end(), program.begin());
    const Pica::SwizzleData swizzle{};
    const auto reg = [](u32 index) { return "r" + std::to_string(index); };
    const std::string glsl =
        Pica::Shader::Generator::GLSL::DecompileProgram(program, swizzle, 4, reg, reg, false, 1);
    REQUIRE_FALSE(glsl.empty());
    CHECK(glsl.find("jmp_to") == std::string::npos);
    CHECK(glsl.find("while (true)") == std::string::npos);
    CHECK_FALSE(Holds(glsl, 1));
    CHECK(Holds(glsl, 2));
    CHECK(Holds(glsl, 3));
    CHECK_FALSE(Holds(glsl, 6));
}

TEST_CASE("Decided jumps that go in a circle are refused", "[video_core][shader_decompiler]") {
    // 0: NOP; 1: JMPU on bool 0 back to 0; 2: END. With the bool set the program never ends,
    // and the shader is left to the software path; with it clear it is three plain lines.
    const std::vector<u32> code = {
        Plain(OpCode::Id::NOP),
        FlowBool(OpCode::Id::JMPU, 0, 0),
        Plain(OpCode::Id::END),
    };
    CHECK(Decompile(code, 1).empty());
    CHECK_FALSE(Decompile(code, 0).empty());
}

TEST_CASE("A circle of decided jumps with a way out is refused too",
          "[video_core][shader_decompiler]") {
    // 0: NOP; 1: IFC, then 2: END, no else; 3: JMPU on bool 0 back to 0; 4: END. With the
    // bool set this is a loop that the END at 2 leaves when the condition codes say so. The
    // analyzer takes it for a program that always ends, so the writer has to notice that it
    // follows the jump at 3 twice. With the bool clear the jump is left out.
    const std::vector<u32> code = {
        Plain(OpCode::Id::NOP),           Flow(OpCode::Id::IFC, 3), Plain(OpCode::Id::END),
        FlowBool(OpCode::Id::JMPU, 0, 0), Plain(OpCode::Id::END),
    };
    CHECK(Decompile(code, 1).empty());
    const std::string glsl = Decompile(code, 0);
    REQUIRE_FALSE(glsl.empty());
    CHECK(Holds(glsl, 4));
    CHECK_FALSE(GenerateAndCompile(code, 0).empty());
}

TEST_CASE("A decided jump among jumps on the condition codes goes to a label",
          "[video_core][shader_decompiler]") {
    // 0: JMPC to 4; 1: JMPU on bool 0 to 5, taken; 2-3: NOP, not reached; 4: NOP; 5: END.
    const std::vector<u32> code = {
        Flow(OpCode::Id::JMPC, 4), FlowBool(OpCode::Id::JMPU, 5, 0), Plain(OpCode::Id::NOP),
        Plain(OpCode::Id::NOP),    Plain(OpCode::Id::NOP),           Plain(OpCode::Id::END),
    };
    const std::string glsl = Decompile(code, 1);
    REQUIRE_FALSE(glsl.empty());
    CHECK(glsl.find("jmp_to = 5u;") != std::string::npos);
    CHECK(glsl.find("if (jmp_to <= 5u)") != std::string::npos);
    CHECK_FALSE(Holds(glsl, 2));
    CHECK_FALSE(Holds(glsl, 3));
    CHECK(Holds(glsl, 4));
    CHECK(glsl.find("uniforms.b") == std::string::npos);
    CHECK_FALSE(GenerateAndCompile(code, 1).empty());

    // The same with the decided jump going backward, which needs the loop and switch:
    // 0: NOP; 1: JMPC to 4; 2: JMPU back to 0; 3: NOP, not reached; 4: END.
    const std::vector<u32> backward = {
        Plain(OpCode::Id::NOP), Flow(OpCode::Id::JMPC, 4), FlowBool(OpCode::Id::JMPU, 0, 0),
        Plain(OpCode::Id::NOP), Plain(OpCode::Id::END),
    };
    const std::string loop = Decompile(backward, 1);
    REQUIRE_FALSE(loop.empty());
    CHECK(loop.find("{ jmp_to = 0u; break; }") != std::string::npos);
    CHECK_FALSE(Holds(loop, 3));
    CHECK_FALSE(GenerateAndCompile(backward, 1).empty());
}

TEST_CASE("The bools that a program's jumps test tell its vertex shaders apart",
          "[video_core][shader_decompiler]") {
    // 0: JMPU on bool 14 to 2; 1: IFU on bool 3 around nothing; 2: END.
    Pica::ShaderSetup setup;
    Pica::ProgramCode program{};
    program[0] = FlowBool(OpCode::Id::JMPU, 2, 14);
    program[1] = FlowBool(OpCode::Id::IFU, 2, 3);
    program[2] = Plain(OpCode::Id::END);
    setup.UpdateProgramCode(program);
    setup.UpdateSwizzleData(Pica::SwizzleData{});
    CHECK(setup.GetJumpBoolMask() == 1 << 14);

    auto regs = std::make_unique<Pica::RegsInternal>();
    regs->vs.bool_uniforms.Assign(0xFFFF);
    const Pica::Shader::Generator::PicaVSConfig all_set{*regs, setup};
    CHECK(all_set.state.jump_bools == 1 << 14);
    // A bool that only an IF tests is left to the shader and makes no new configuration.
    regs->vs.bool_uniforms.Assign(0xFFFF & ~(1 << 3));
    CHECK(Pica::Shader::Generator::PicaVSConfig{*regs, setup} == all_set);
    regs->vs.bool_uniforms.Assign(0xFFFF & ~(1 << 14));
    CHECK_FALSE(Pica::Shader::Generator::PicaVSConfig{*regs, setup} == all_set);

    // The mask follows the program.
    setup.UpdateProgramCode(0, FlowBool(OpCode::Id::JMPU, 2, 5));
    CHECK(setup.GetJumpBoolMask() == 1 << 5);
}
