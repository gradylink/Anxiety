#include "anxiety/assembler.hpp"

#include <keystone/keystone.h>

#include <format>

namespace anxiety {

Assembler::Assembler() {
  ks_engine *ks = nullptr;
  if (ks_open(KS_ARCH_ARM, KS_MODE_THUMB, &ks) != KS_ERR_OK) {
    throw AssemblerError("failed to initialize Keystone (ARM/Thumb)");
  }
  handle_ = ks;
}

Assembler::~Assembler() {
  if (handle_ != nullptr) ks_close(static_cast<ks_engine *>(handle_));
}

std::vector<std::uint8_t> Assembler::assemble(std::uint32_t va, const std::string &asmText) const {
  auto *ks = static_cast<ks_engine *>(handle_);

  unsigned char *encoding = nullptr;
  std::size_t encodingSize = 0;
  std::size_t statementCount = 0;

  if (ks_asm(ks, asmText.c_str(), va, &encoding, &encodingSize, &statementCount) != 0) {
    ks_err err = ks_errno(ks);
    throw AssemblerError(std::format("failed to assemble at {:#x} (near statement {}): {}", va, statementCount, ks_strerror(err)));
  }

  std::vector<std::uint8_t> bytes(encoding, encoding + encodingSize);
  ks_free(encoding);
  return bytes;
}

} // namespace anxiety
