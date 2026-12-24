#include "anxiety/patch_registry.hpp"

#include "anxiety/pattern.hpp"

#include <algorithm>
#include <cstring>
#include <format>

namespace anxiety {

namespace {

constexpr std::uint8_t kMagic[4] = {'A', 'N', 'X', 'R'};
constexpr std::uint16_t kFormatVersion = 2;
constexpr std::uint32_t kHeaderSize = 36;
constexpr std::uint32_t kRecordSize = 40;
constexpr std::uint32_t kNameFieldSize = 20;

} // namespace

PatchRegistry::PatchRegistry(FirmwareImage &image, std::uint32_t headerVa) : image_(&image), headerVa_(headerVa) {}

std::uint32_t PatchRegistry::recordVa(std::uint32_t index) const { return headerVa_ + kHeaderSize + index * kRecordSize; }

std::optional<PatchRegistry> PatchRegistry::find(FirmwareImage &image) {
  std::vector<std::uint32_t> hits = findBytes(image, std::span(kMagic, 4));
  for (std::uint32_t va : hits) {
    if (!image.contains(va, kHeaderSize)) continue;

    std::uint16_t formatVersion = image.readU16(va + 4);
    std::uint32_t regionVa = image.readU32(va + 8);
    std::uint32_t regionEndVa = image.readU32(va + 12);
    std::uint32_t nextFreeVa = image.readU32(va + 16);
    std::uint32_t capacity = image.readU32(va + 20);

    if (formatVersion != kFormatVersion) continue;
    if (regionVa != va) continue;
    if (regionEndVa <= regionVa) continue;
    if (nextFreeVa < va + kHeaderSize + capacity * kRecordSize) continue;
    if (nextFreeVa > regionEndVa) continue;
    if (!image.contains(regionVa, regionEndVa - regionVa)) continue;

    PatchRegistry registry(image, va);
    image.setFreeSpaceRange(nextFreeVa, regionEndVa);
    if (auto ram = registry.ramRegion()) {
      std::uint32_t ramNextFreeVa = image.readU32(va + 32);
      image.setFreeRamRange(ramNextFreeVa, ram->endVa);
    }
    return registry;
  }
  return std::nullopt;
}

PatchRegistry PatchRegistry::create(FirmwareImage &image, std::uint32_t minFreeBytes, std::uint32_t capabilityCapacity) {
  std::uint32_t tableSize = kHeaderSize + capabilityCapacity * kRecordSize;
  std::vector<FreeSpaceRun> runs = findFreeSpace(image, tableSize + minFreeBytes);
  if (runs.empty()) {
    throw PatchRegistryError(std::format("no free-space run of at least {} bytes found to create a patch registry in", tableSize + minFreeBytes));
  }

  const FreeSpaceRun &run = runs[0];
  std::uint32_t headerVa = run.va;
  std::uint32_t regionEndVa = run.va + run.length;
  std::uint32_t nextFreeVa = headerVa + tableSize;

  image.writeBytes(headerVa, std::span(kMagic, 4));
  image.writeU16(headerVa + 4, kFormatVersion);
  image.writeU16(headerVa + 6, 0); // capability_count
  image.writeU32(headerVa + 8, headerVa);
  image.writeU32(headerVa + 12, regionEndVa);
  image.writeU32(headerVa + 16, nextFreeVa);
  image.writeU32(headerVa + 20, capabilityCapacity);
  image.writeU32(headerVa + 24, 0); // ramRegionVa: 0 == no RAM pool claimed yet
  image.writeU32(headerVa + 28, 0); // ramRegionEndVa
  image.writeU32(headerVa + 32, 0); // ramNextFreeVa

  std::vector<std::uint8_t> zeros(capabilityCapacity * kRecordSize, 0);
  image.writeBytes(headerVa + kHeaderSize, zeros);

  PatchRegistry registry(image, headerVa);
  image.setFreeSpaceRange(nextFreeVa, regionEndVa);
  return registry;
}

std::optional<CapabilityRecord> PatchRegistry::findCapability(std::string_view name) const {
  std::uint16_t count = image_->readU16(headerVa_ + 6);
  for (std::uint16_t i = 0; i < count; ++i) {
    std::uint32_t va = recordVa(i);
    std::vector<std::uint8_t> nameBytes = image_->readBytes(va, kNameFieldSize);
    std::size_t nameLen = 0;
    while (nameLen < nameBytes.size() && nameBytes[nameLen] != 0) ++nameLen;
    std::string_view recordName(reinterpret_cast<const char *>(nameBytes.data()), nameLen);
    if (recordName != name) continue;

    CapabilityRecord record;
    record.name = std::string(recordName);
    record.version = image_->readU16(va + 20);
    for (int e = 0; e < 4; ++e) record.exports[e] = image_->readU32(va + 24 + e * 4);
    return record;
  }
  return std::nullopt;
}

void PatchRegistry::registerCapability(std::string_view name, std::uint16_t version, std::array<std::uint32_t, 4> exports) {
  if (name.size() >= kNameFieldSize) throw PatchRegistryError(std::format("capability name '{}' is too long (max {} bytes)", name, kNameFieldSize - 1));
  if (findCapability(name)) throw PatchRegistryError(std::format("capability '{}' is already registered in this firmware's patch registry", name));

  std::uint16_t count = image_->readU16(headerVa_ + 6);
  std::uint32_t capacity = image_->readU32(headerVa_ + 20);
  if (count >= capacity) throw PatchRegistryError("patch registry is full -- no room for another capability record");

  std::uint32_t va = recordVa(count);
  std::vector<std::uint8_t> nameBytes(kNameFieldSize, 0);
  std::memcpy(nameBytes.data(), name.data(), name.size());
  image_->writeBytes(va, nameBytes);
  image_->writeU16(va + 20, version);
  image_->writeU16(va + 22, 0);
  for (int e = 0; e < 4; ++e) image_->writeU32(va + 24 + e * 4, exports[e]);

  image_->writeU16(headerVa_ + 6, static_cast<std::uint16_t>(count + 1));
}

void PatchRegistry::syncNextFree(const FirmwareImage &image) { image_->writeU32(headerVa_ + 16, image.freeSpaceCursor()); }

bool PatchRegistry::hasRamRegion() const { return image_->readU32(headerVa_ + 24) != 0; }

std::optional<PatchRegistry::RamRegion> PatchRegistry::ramRegion() const {
  if (!hasRamRegion()) return std::nullopt;
  return RamRegion{image_->readU32(headerVa_ + 24), image_->readU32(headerVa_ + 28)};
}

void PatchRegistry::claimRamRegion(std::uint32_t va, std::uint32_t endVa) {
  if (hasRamRegion()) throw PatchRegistryError("a RAM pool region is already claimed in this firmware's patch registry -- it can't be claimed twice");
  if (endVa <= va) throw PatchRegistryError(std::format("RAM pool region {:#x}..{:#x} is empty or inverted", va, endVa));
  image_->writeU32(headerVa_ + 24, va);
  image_->writeU32(headerVa_ + 28, endVa);
  image_->writeU32(headerVa_ + 32, va);
}

void PatchRegistry::syncNextFreeRam(const FirmwareImage &image) { image_->writeU32(headerVa_ + 32, image.freeRamCursor()); }

} // namespace anxiety
