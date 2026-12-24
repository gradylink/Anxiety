#include "anxiety/firmware_image.hpp"

#include <bit>
#include <cstdio>
#include <format>

namespace anxiety {

namespace {

std::vector<std::uint8_t> readWholeFile(const std::string &path) {
  std::FILE *f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) throw FirmwareImageError(std::format("could not open '{}' for reading", path));

  std::fseek(f, 0, SEEK_END);
  long length = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (length < 0) {
    std::fclose(f);
    throw FirmwareImageError(std::format("could not determine size of '{}'", path));
  }

  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
  std::size_t read = bytes.empty() ? 0 : std::fread(bytes.data(), 1, bytes.size(), f);
  std::fclose(f);
  if (read != bytes.size()) throw FirmwareImageError(std::format("short read on '{}'", path));
  return bytes;
}

} // namespace

FirmwareImage::FirmwareImage(std::vector<std::uint8_t> bytes, std::uint32_t baseVa, std::uint32_t headerSize)
    : bytes_(std::move(bytes)), baseVa_(baseVa), headerSize_(headerSize) {}

FirmwareImage FirmwareImage::loadFromFile(const std::string &path, std::uint32_t baseVa, std::uint32_t headerSize) {
  return FirmwareImage(readWholeFile(path), baseVa, headerSize);
}

void FirmwareImage::saveToFile(const std::string &path) const {
  std::FILE *f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) throw FirmwareImageError(std::format("could not open '{}' for writing", path));
  std::size_t written = bytes_.empty() ? 0 : std::fwrite(bytes_.data(), 1, bytes_.size(), f);
  std::fclose(f);
  if (written != bytes_.size()) throw FirmwareImageError(std::format("short write on '{}'", path));
}

std::size_t FirmwareImage::vaToOffset(std::uint32_t va) const {
  if (va < baseVa_) throw FirmwareImageError(std::format("address {:#x} is below base VA {:#x}", va, baseVa_));
  std::uint64_t offset = static_cast<std::uint64_t>(va) - baseVa_ + headerSize_;
  if (offset > bytes_.size()) throw FirmwareImageError(std::format("address {:#x} (offset {:#x}) is outside the {} byte image", va, offset, bytes_.size()));
  return static_cast<std::size_t>(offset);
}

std::uint32_t FirmwareImage::offsetToVa(std::size_t offset) const {
  if (offset < headerSize_) throw FirmwareImageError(std::format("offset {:#x} is inside the {} byte container header", offset, headerSize_));
  return static_cast<std::uint32_t>(offset - headerSize_ + baseVa_);
}

bool FirmwareImage::contains(std::uint32_t va, std::size_t length) const {
  if (va < baseVa_) return false;
  std::uint64_t offset = static_cast<std::uint64_t>(va) - baseVa_ + headerSize_;
  return offset + length <= bytes_.size();
}

std::uint8_t FirmwareImage::readU8(std::uint32_t va) const { return bytes_[vaToOffset(va)]; }

std::uint16_t FirmwareImage::readU16(std::uint32_t va) const {
  std::size_t o = vaToOffset(va);
  if (o + 2 > bytes_.size()) throw FirmwareImageError(std::format("16-bit read at {:#x} runs past end of image", va));
  return static_cast<std::uint16_t>(bytes_[o] | (bytes_[o + 1] << 8));
}

std::uint32_t FirmwareImage::readU32(std::uint32_t va) const {
  std::size_t o = vaToOffset(va);
  if (o + 4 > bytes_.size()) throw FirmwareImageError(std::format("32-bit read at {:#x} runs past end of image", va));
  return static_cast<std::uint32_t>(bytes_[o]) | (static_cast<std::uint32_t>(bytes_[o + 1]) << 8) | (static_cast<std::uint32_t>(bytes_[o + 2]) << 16) |
         (static_cast<std::uint32_t>(bytes_[o + 3]) << 24);
}

std::vector<std::uint8_t> FirmwareImage::readBytes(std::uint32_t va, std::size_t length) const {
  std::size_t o = vaToOffset(va);
  if (o + length > bytes_.size()) throw FirmwareImageError(std::format("{} byte read at {:#x} runs past end of image", length, va));
  return std::vector<std::uint8_t>(bytes_.begin() + static_cast<std::ptrdiff_t>(o), bytes_.begin() + static_cast<std::ptrdiff_t>(o + length));
}

std::string FirmwareImage::readCString(std::uint32_t va, std::size_t maxLength) const {
  std::size_t o = vaToOffset(va);
  std::size_t end = o;
  std::size_t limit = std::min(bytes_.size(), o + maxLength);
  while (end < limit && bytes_[end] != 0) ++end;
  if (end == limit && (end >= bytes_.size() || bytes_[end] != 0)) throw FirmwareImageError(std::format("no NUL terminator within {} bytes of {:#x}", maxLength, va));
  return std::string(bytes_.begin() + static_cast<std::ptrdiff_t>(o), bytes_.begin() + static_cast<std::ptrdiff_t>(end));
}

void FirmwareImage::writeU8(std::uint32_t va, std::uint8_t value) { bytes_[vaToOffset(va)] = value; }

void FirmwareImage::writeU16(std::uint32_t va, std::uint16_t value) {
  std::size_t o = vaToOffset(va);
  if (o + 2 > bytes_.size()) throw FirmwareImageError(std::format("16-bit write at {:#x} runs past end of image", va));
  bytes_[o] = static_cast<std::uint8_t>(value & 0xff);
  bytes_[o + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
}

void FirmwareImage::writeU32(std::uint32_t va, std::uint32_t value) {
  std::size_t o = vaToOffset(va);
  if (o + 4 > bytes_.size()) throw FirmwareImageError(std::format("32-bit write at {:#x} runs past end of image", va));
  bytes_[o] = static_cast<std::uint8_t>(value & 0xff);
  bytes_[o + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
  bytes_[o + 2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
  bytes_[o + 3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
}

void FirmwareImage::writeBytes(std::uint32_t va, std::span<const std::uint8_t> data) {
  std::size_t o = vaToOffset(va);
  if (o + data.size() > bytes_.size()) throw FirmwareImageError(std::format("{} byte write at {:#x} runs past end of image", data.size(), va));
  std::copy(data.begin(), data.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(o));
}

void FirmwareImage::writeThumb16Nop(std::uint32_t va) { writeU16(va, 0x46C0); }

void FirmwareImage::setFreeSpaceRange(std::uint32_t startVa, std::uint32_t endVa) {
  if (endVa <= startVa) throw FirmwareImageError(std::format("free-space range {:#x}..{:#x} is empty or inverted", startVa, endVa));
  freeSpaceStart_ = startVa;
  freeSpaceEnd_ = endVa;
  freeSpaceCursor_ = startVa;
}

std::uint32_t FirmwareImage::allocate(std::size_t byteCount, std::size_t alignment) {
  if (!freeSpaceStart_.has_value()) throw FirmwareImageError("no free-space range configured (call setFreeSpaceRange / pass --free-space first)");

  std::uint32_t aligned = static_cast<std::uint32_t>((freeSpaceCursor_ + (alignment - 1)) & ~(alignment - 1));
  std::uint64_t end = static_cast<std::uint64_t>(aligned) + byteCount;
  if (end > *freeSpaceEnd_)
    throw FirmwareImageError(std::format("free-space range exhausted: need {} bytes at {:#x}, range ends at {:#x}", byteCount, aligned, *freeSpaceEnd_));

  if (!contains(aligned, byteCount))
    throw FirmwareImageError(std::format("free-space range {:#x}..{:#x} is outside the loaded image", aligned, static_cast<std::uint32_t>(end)));

  freeSpaceCursor_ = static_cast<std::uint32_t>(end);
  reserve(aligned, byteCount);
  return aligned;
}

void FirmwareImage::setFreeRamRange(std::uint32_t startVa, std::uint32_t endVa) {
  if (endVa <= startVa) throw FirmwareImageError(std::format("free-RAM range {:#x}..{:#x} is empty or inverted", startVa, endVa));
  freeRamStart_ = startVa;
  freeRamEnd_ = endVa;
  freeRamCursor_ = startVa;
}

std::uint32_t FirmwareImage::allocateRam(std::size_t byteCount, std::size_t alignment) {
  if (!freeRamStart_.has_value()) throw FirmwareImageError("no free-RAM range configured (call setFreeRamRange / pdfw.set_free_ram_range first)");

  std::uint32_t aligned = static_cast<std::uint32_t>((freeRamCursor_ + (alignment - 1)) & ~(alignment - 1));
  std::uint64_t end = static_cast<std::uint64_t>(aligned) + byteCount;
  if (end > *freeRamEnd_)
    throw FirmwareImageError(std::format("free-RAM range exhausted: need {} bytes at {:#x}, range ends at {:#x}", byteCount, aligned, *freeRamEnd_));

  freeRamCursor_ = static_cast<std::uint32_t>(end);
  reserve(aligned, byteCount);
  return aligned;
}

void FirmwareImage::reserve(std::uint32_t va, std::size_t length) {
  reservedRanges_.emplace_back(va, static_cast<std::uint32_t>(va + length));
}

bool FirmwareImage::isReserved(std::uint32_t va) const {
  for (const auto &[start, end] : reservedRanges_) {
    if (va >= start && va < end) return true;
  }
  return false;
}

} // namespace anxiety
