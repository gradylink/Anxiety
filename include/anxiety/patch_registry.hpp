#pragma once

#include "anxiety/firmware_image.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace anxiety {

class PatchRegistryError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

struct CapabilityRecord {
  std::string name;
  std::uint16_t version;
  std::array<std::uint32_t, 4> exports;
};

class PatchRegistry {
public:
  static constexpr std::uint32_t defaultCapabilityCapacity = 16;

  static std::optional<PatchRegistry> find(FirmwareImage &image);

  static PatchRegistry create(FirmwareImage &image, std::uint32_t minFreeBytes, std::uint32_t capabilityCapacity = defaultCapabilityCapacity);

  std::optional<CapabilityRecord> findCapability(std::string_view name) const;
  void registerCapability(std::string_view name, std::uint16_t version, std::array<std::uint32_t, 4> exports);

  void syncNextFree(const FirmwareImage &image);

  struct RamRegion {
    std::uint32_t va;
    std::uint32_t endVa;
  };
  bool hasRamRegion() const;
  std::optional<RamRegion> ramRegion() const;
  void claimRamRegion(std::uint32_t va, std::uint32_t endVa);
  void syncNextFreeRam(const FirmwareImage &image);

private:
  explicit PatchRegistry(FirmwareImage &image, std::uint32_t headerVa);

  FirmwareImage *image_;
  std::uint32_t headerVa_;

  std::uint32_t recordVa(std::uint32_t index) const;
};

} // namespace anxiety
