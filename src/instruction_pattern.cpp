#include "anxiety/instruction_pattern.hpp"

#include <stdexcept>

namespace anxiety {

namespace {

std::string substitutePlaceholders(const std::string &instruction, const std::string &value) {
  std::string line = instruction;
  std::size_t pos;
  while ((pos = line.find('?')) != std::string::npos) {
    line.replace(pos, 1, value);
  }
  return line;
}

} // namespace

InstructionPatternResult buildInstructionPattern(const Assembler &assembler, const std::vector<std::string> &instructions) {
  if (instructions.empty()) throw AssemblerError("instruction pattern: instruction list is empty");

  constexpr std::uint32_t kPlaceholderVa = 0x1000;

  InstructionPatternResult result;
  std::uint32_t offset = 0;

  for (std::size_t i = 0; i < instructions.size(); ++i) {
    std::vector<std::uint8_t> a = assembler.assemble(kPlaceholderVa, substitutePlaceholders(instructions[i], "0"));
    std::vector<std::uint8_t> b = assembler.assemble(kPlaceholderVa, substitutePlaceholders(instructions[i], "4"));
    if (a.size() != b.size()) {
      throw AssemblerError("instruction pattern: instruction " + std::to_string(i + 1) +
          " (\"" + instructions[i] + "\") encoded to a different size for the two '?' substitutions -- "
          "pick a '?' position whose encoded width doesn't depend on its value");
    }

    result.instructionOffsets.push_back(offset);
    for (std::size_t j = 0; j < a.size(); ++j) {
      result.pattern.push_back(a[j] == b[j] ? std::optional<std::uint8_t>(a[j]) : std::nullopt);
    }
    offset += static_cast<std::uint32_t>(a.size());
  }

  return result;
}

} // namespace anxiety
