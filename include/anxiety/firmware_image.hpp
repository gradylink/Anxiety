#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace anxiety {

class FirmwareImageError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class FirmwareImage {
public:
  static constexpr std::uint32_t defaultBaseVa = 0x24000000;
  static constexpr std::uint32_t defaultHeaderSize = 0x20;

  explicit FirmwareImage(std::vector<std::uint8_t> bytes, std::uint32_t baseVa = defaultBaseVa, std::uint32_t headerSize = defaultHeaderSize);

  static FirmwareImage loadFromFile(const std::string &path, std::uint32_t baseVa = defaultBaseVa, std::uint32_t headerSize = defaultHeaderSize);
  void saveToFile(const std::string &path) const;

  std::uint32_t baseVa() const { return baseVa_; }
  std::uint32_t headerSize() const { return headerSize_; }
  std::size_t size() const { return bytes_.size(); }
  const std::vector<std::uint8_t> &bytes() const { return bytes_; }

  std::size_t vaToOffset(std::uint32_t va) const;
  std::uint32_t offsetToVa(std::size_t offset) const;
  bool contains(std::uint32_t va, std::size_t length = 1) const;

  std::uint8_t readU8(std::uint32_t va) const;
  std::uint16_t readU16(std::uint32_t va) const;
  std::uint32_t readU32(std::uint32_t va) const;
  std::vector<std::uint8_t> readBytes(std::uint32_t va, std::size_t length) const;
  std::string readCString(std::uint32_t va, std::size_t maxLength = 4096) const;

  void writeU8(std::uint32_t va, std::uint8_t value);
  void writeU16(std::uint32_t va, std::uint16_t value);
  void writeU32(std::uint32_t va, std::uint32_t value);
  void writeBytes(std::uint32_t va, std::span<const std::uint8_t> data);

  void writeThumb16Nop(std::uint32_t va);

  void setFreeSpaceRange(std::uint32_t startVa, std::uint32_t endVa);
  std::uint32_t allocate(std::size_t byteCount, std::size_t alignment = 4);
  std::uint32_t freeSpaceCursor() const { return freeSpaceCursor_; }

  void setFreeRamRange(std::uint32_t startVa, std::uint32_t endVa);
  std::uint32_t allocateRam(std::size_t byteCount, std::size_t alignment = 4);
  std::uint32_t freeRamCursor() const { return freeRamCursor_; }

  void reserve(std::uint32_t va, std::size_t length);
  bool isReserved(std::uint32_t va) const;

private:
  std::vector<std::uint8_t> bytes_;
  std::uint32_t baseVa_;
  std::uint32_t headerSize_;
  std::optional<std::uint32_t> freeSpaceStart_;
  std::optional<std::uint32_t> freeSpaceEnd_;
  std::uint32_t freeSpaceCursor_ = 0;
  std::optional<std::uint32_t> freeRamStart_;
  std::optional<std::uint32_t> freeRamEnd_;
  std::uint32_t freeRamCursor_ = 0;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> reservedRanges_;
};

} // namespace anxiety
