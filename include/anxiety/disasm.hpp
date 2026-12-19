#pragma once

#include "anxiety/firmware_image.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace anxiety {

class DisassemblerError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

struct Instruction {
  std::uint32_t address;
  std::uint8_t size;
  std::string mnemonic;
  std::string opStr;
};

class Disassembler {
public:
  Disassembler();
  ~Disassembler();
  Disassembler(const Disassembler &) = delete;
  Disassembler &operator=(const Disassembler &) = delete;

  std::vector<Instruction> disassemble(const FirmwareImage &image, std::uint32_t va, std::size_t byteCount) const;

  std::vector<std::uint32_t> findCallsTo(const FirmwareImage &image, std::uint32_t targetVa) const;

private:
  std::size_t handle_; // I'm keep Capstone a private dependency so this uses the internal type
};

} // namespace anxiety
