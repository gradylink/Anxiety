#include "anxiety/runtime_helpers.hpp"

#include "anxiety/instruction_pattern.hpp"
#include "anxiety/pattern.hpp"

#include <map>
#include <optional>

namespace anxiety {

namespace {

struct HelperPattern {
  std::uint32_t entryBackup;
  std::vector<std::string> instructions;
};

const std::map<std::string, HelperPattern> &helperPatterns() {
  static const std::map<std::string, HelperPattern> table = {
    {"__aeabi_dsub",
     {0,
      {
        "eor r3, r3, #0x80000000",
        "push {r4, r5, lr}",
      }}},
    {"__aeabi_dadd",
     {0,
      {
        "push {r4, r5, lr}",
        "lsl.w r4, r1, #1",
        "lsl.w r5, r3, #1",
        "teq.w r4, r5",
        "it eq",
      }}},
    {"__aeabi_ui2d",
     {0xa,
      {
        "push {r4, r5, lr}",
        "mov.w r4, #0x400",
        "add.w r4, r4, #0x32",
        "mov.w r5, #0",
      }}},
    {"__aeabi_i2d",
     {0xa,
      {
        "push {r4, r5, lr}",
        "mov.w r4, #0x400",
        "add.w r4, r4, #0x32",
        "ands r5, r0, #0x80000000",
      }}},
    {"__aeabi_f2d",
     {0,
      {
        "lsls r2, r0, #1",
        "asr.w r1, r2, #3",
        "rrx r1, r1",
        "lsl.w r0, r2, #0x1c",
      }}},
    {"__aeabi_dmul",
     {0x20,
      {
        "add r4, r5",
        "eor.w r6, r1, r3",
        "bic.w r1, r1, ip, lsl #21",
        "bic.w r3, r3, ip, lsl #21",
      }}},
    {"__aeabi_ddiv",
     {0x20,
      {
        "sub.w r4, r4, r5",
        "eor.w lr, r1, r3",
        "orrs.w r5, r2, r3, lsl #12",
        "lsl.w r1, r1, #0xc",
      }}},
    {"__aeabi_d2iz",
     {0,
      {
        "lsl.w r2, r1, #1",
        "adds.w r2, r2, #0x200000",
      }}},
    {"__aeabi_d2f",
     {0,
      {
        "lsl.w r2, r1, #1",
        "subs.w r3, r2, #0x70000000",
      }}},
  };
  return table;
}

} // namespace

const std::vector<std::string> &knownRuntimeHelperNames() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> v;
    for (const auto &[name, pattern] : helperPatterns()) v.push_back(name);
    return v;
  }();
  return names;
}

std::optional<std::uint32_t> findRuntimeHelper(const FirmwareImage &image, const Assembler &assembler, const std::string &name) {
  const std::map<std::string, HelperPattern> &table = helperPatterns();
  auto it = table.find(name);
  if (it == table.end()) return std::nullopt;

  InstructionPatternResult built = buildInstructionPattern(assembler, it->second.instructions);
  std::vector<std::uint32_t> matches = findPattern(image, built.pattern);
  if (matches.size() != 1) return std::nullopt;

  return matches.front() - it->second.entryBackup;
}

} // namespace anxiety
