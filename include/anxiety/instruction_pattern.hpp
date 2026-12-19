#pragma once

#include "anxiety/assembler.hpp"
#include "anxiety/pattern.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace anxiety {

struct InstructionPatternResult {
  BytePattern pattern;
  std::vector<std::uint32_t> instructionOffsets;
};

InstructionPatternResult buildInstructionPattern(const Assembler &assembler, const std::vector<std::string> &instructions);

} // namespace anxiety
