#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace anxiety {

class AssemblerError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class Assembler {
public:
  Assembler();
  ~Assembler();
  Assembler(const Assembler &) = delete;
  Assembler &operator=(const Assembler &) = delete;

  std::vector<std::uint8_t> assemble(std::uint32_t va, const std::string &asmText) const;

private:
  void *handle_; // not using keystone types in the public API, same as disasm.hpp
};

} // namespace anxiety
