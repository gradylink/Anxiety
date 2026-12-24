#include "anxiety/instruction_pattern.hpp"

#include <optional>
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

namespace {

constexpr std::uint32_t placeholderVa = 0x1000;
constexpr std::uint32_t farProbeValues[] = {0, 4, 0xF, 0xFF, 0xFFF, 0xFFFF, 0xFFFFF, 0xC0000};
constexpr std::int32_t nearPlaceholderOffsets[] = {2, 4, 8, 16, -2, -4, -8, -16};

} // namespace

InstructionPatternResult buildInstructionPattern(const Assembler &assembler, const std::vector<std::string> &instructions) {
  if (instructions.empty()) throw AssemblerError("instruction pattern: instruction list is empty");

  InstructionPatternResult result;
  std::uint32_t offset = 0;

  for (std::size_t i = 0; i < instructions.size(); ++i) {
    std::vector<std::vector<std::uint8_t>> smallestGroup;

    auto considerProbe = [&](const std::string &valueText) {
      std::vector<std::uint8_t> candidate;
      try {
        candidate = assembler.assemble(placeholderVa, substitutePlaceholders(instructions[i], valueText));
      } catch (const AssemblerError &) {
        return;
      }
      if (candidate.empty()) return;
      if (smallestGroup.empty() || candidate.size() < smallestGroup.front().size()) {
        smallestGroup.clear();
        smallestGroup.push_back(std::move(candidate));
      } else if (candidate.size() == smallestGroup.front().size()) {
        smallestGroup.push_back(std::move(candidate));
      }
    };

    for (std::uint32_t probe : farProbeValues) {
      considerProbe(std::to_string(probe));
    }
    for (std::int32_t delta : nearPlaceholderOffsets) {
      std::int64_t target = static_cast<std::int64_t>(placeholderVa) + delta;
      if (target < 0) continue;
      considerProbe(std::to_string(static_cast<std::uint32_t>(target)));
    }

    if (smallestGroup.empty()) {
      throw AssemblerError("instruction pattern: instruction " + std::to_string(i + 1) + " (\"" + instructions[i] + "\") did not assemble for any '?' probe value tried");
    }

    const std::vector<std::uint8_t> &a = smallestGroup.front();
    std::vector<std::optional<std::uint8_t>> mask(a.size());
    for (std::size_t j = 0; j < a.size(); ++j) mask[j] = a[j];

    for (std::size_t k = 1; k < smallestGroup.size(); ++k) {
      const std::vector<std::uint8_t> &candidate = smallestGroup[k];
      for (std::size_t j = 0; j < a.size(); ++j) {
        if (mask[j].has_value() && *mask[j] != candidate[j]) mask[j] = std::nullopt;
      }
    }

    result.instructionOffsets.push_back(offset);
    for (std::size_t j = 0; j < a.size(); ++j) {
      result.pattern.push_back(mask[j]);
    }
    offset += static_cast<std::uint32_t>(a.size());
  }

  return result;
}

} // namespace anxiety
