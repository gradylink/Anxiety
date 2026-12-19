#pragma once

#include "anxiety/firmware_image.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace anxiety {

using BytePattern = std::vector<std::optional<std::uint8_t>>;

BytePattern parseBytePattern(const std::string &text);

std::vector<std::uint32_t> findPattern(const FirmwareImage &image, const BytePattern &pattern);
std::vector<std::uint32_t> findBytes(const FirmwareImage &image, std::span<const std::uint8_t> needle);

struct FreeSpaceRun {
  std::uint32_t va;
  std::uint32_t length;
};

std::vector<FreeSpaceRun> findFreeSpace(const FirmwareImage &image, std::uint32_t minLength);

} // namespace anxiety
