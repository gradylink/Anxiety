#pragma once

#include "anxiety/assembler.hpp"
#include "anxiety/disasm.hpp"
#include "anxiety/firmware_image.hpp"
#include "anxiety/patch_container.hpp"
#include "anxiety/patch_log.hpp"
#include "anxiety/patch_registry.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

struct lua_State;

namespace anxiety {

class PatchVmError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class PatchVm {
public:
  explicit PatchVm(
    FirmwareImage &image,
    const PatchPackage &package,
    std::function<void(const std::string &)> logFn = nullptr,
    const std::map<std::string, std::uint32_t> *symbols = nullptr
  );
  ~PatchVm();

  PatchVm(const PatchVm &) = delete;
  PatchVm &operator=(const PatchVm &) = delete;

  void run();

private:
  FirmwareImage &image_;
  const PatchPackage &package_;
  std::function<void(const std::string &)> logFn_;
  const std::map<std::string, std::uint32_t> *symbols_;
  lua_State *lua_ = nullptr;
  Disassembler disassembler_;
  Assembler assembler_;
  std::optional<PatchRegistry> registry_;

  void registerApi();
};

} // namespace anxiety
