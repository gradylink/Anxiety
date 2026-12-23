#pragma once

#include "anxiety/firmware_image.hpp"
#include "anxiety/patch_container.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace anxiety {

class PatchLogError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class PatchLog {
public:
  static std::optional<PatchLog> find(FirmwareImage &image);
  static PatchLog ensure(FirmwareImage &image, std::uint32_t minFreeBytes);

  static std::uint32_t entrySize(const PatchMetadata &metadata);

  void append(const PatchMetadata &metadata);

  bool contains(std::string_view id) const;

private:
  explicit PatchLog(FirmwareImage &image, std::uint32_t headerVa);

  FirmwareImage *image_;
  std::uint32_t headerVa_;
};

} // namespace anxiety
