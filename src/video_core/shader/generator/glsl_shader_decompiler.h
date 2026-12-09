// Copyright 2017 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <functional>
#include <string>
#include "video_core/pica/shader_setup.h"

namespace Pica::Shader::Generator::GLSL {

using RegGetter = std::function<std::string(u32)>;

// Claudhar: `jump_bools` holds the values of the uniform bools that the program's JMPU
// instructions test (PicaVSConfigState::jump_bools). Those jumps are decided while the
// shader is written, so the shader is only right for draws with these values.
std::string DecompileProgram(const Pica::ProgramCode& program_code,
                             const Pica::SwizzleData& swizzle_data, u32 main_offset,
                             const RegGetter& inputreg_getter, const RegGetter& outputreg_getter,
                             bool sanitize_mul, u16 jump_bools);

} // namespace Pica::Shader::Generator::GLSL
