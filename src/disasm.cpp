#include "anxiety/disasm.hpp"

#include <capstone/capstone.h>

namespace anxiety {

Disassembler::Disassembler() {
  csh handle = 0;
  if (cs_open(CS_ARCH_ARM, CS_MODE_THUMB, &handle) != CS_ERR_OK) {
    throw DisassemblerError("failed to initialize Capstone (ARM/Thumb)");
  }
  cs_option(handle, CS_OPT_DETAIL, CS_OPT_ON);
  cs_option(handle, CS_OPT_SKIPDATA, CS_OPT_ON);
  handle_ = handle;
}

Disassembler::~Disassembler() {
  csh handle = handle_;
  cs_close(&handle);
}

std::vector<Instruction> Disassembler::disassemble(const FirmwareImage &image, std::uint32_t va, std::size_t byteCount) const {
  std::vector<std::uint8_t> code = image.readBytes(va, byteCount);

  cs_insn *insns = nullptr;
  std::size_t count = cs_disasm(static_cast<csh>(handle_), code.data(), code.size(), va, 0, &insns);

  std::vector<Instruction> result;
  result.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    const cs_insn &insn = insns[i];
    result.push_back(
      Instruction{
        .address = static_cast<std::uint32_t>(insn.address),
        .size = static_cast<std::uint8_t>(insn.size),
        .mnemonic = insn.mnemonic,
        .opStr = insn.op_str,
      }
    );
  }
  if (insns != nullptr) cs_free(insns, count);
  return result;
}

std::vector<std::uint32_t> Disassembler::findCallsTo(const FirmwareImage &image, std::uint32_t targetVa) const {
  const auto &bytes = image.bytes();
  std::size_t headerSize = image.headerSize();
  std::uint32_t startVa = image.offsetToVa(headerSize);

  cs_insn *insns = cs_malloc(static_cast<csh>(handle_));
  std::vector<std::uint32_t> hits;

  const std::uint8_t *code = bytes.data() + headerSize;
  std::size_t remaining = bytes.size() - headerSize;
  std::uint64_t address = startVa;

  while (cs_disasm_iter(static_cast<csh>(handle_), &code, &remaining, &address, insns)) {
    const cs_insn &insn = *insns;
    if (insn.id != ARM_INS_BL && insn.id != ARM_INS_BLX) continue;
    const cs_detail *detail = insn.detail;
    if (detail == nullptr || detail->arm.op_count == 0) continue;
    const cs_arm_op &op = detail->arm.operands[0];
    if (op.type == ARM_OP_IMM && static_cast<std::uint32_t>(op.imm) == targetVa) {
      hits.push_back(static_cast<std::uint32_t>(insn.address));
    }
  }
  cs_free(insns, 1);
  return hits;
}

} // namespace anxiety
