#pragma once

#include "anxiety/assembler.hpp"
#include "anxiety/firmware_image.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace anxiety {

const std::vector<std::string> &knownRuntimeHelperNames();

std::optional<std::uint32_t> findRuntimeHelper(const FirmwareImage &image, const Assembler &assembler, const std::string &name);

} // namespace anxiety
