#include "anxiety/patch_log.hpp"

#include "anxiety/pattern.hpp"

#include <format>

namespace anxiety {

namespace {

constexpr std::uint8_t magic[4] = {'A', 'N', 'X', 'L'};
constexpr std::uint16_t formatVersion = 1;
constexpr std::uint32_t headerSize = 16;
constexpr std::uint32_t maxFieldLength = 255;
constexpr std::uint32_t maxDependencies = 255;

void appendLenString(std::vector<std::uint8_t> &out, const std::string &s) {
  if (s.size() > maxFieldLength) {
    throw PatchLogError(std::format("patch log field '{}' is too long ({} bytes, max {})", s, s.size(), maxFieldLength));
  }
  out.push_back(static_cast<std::uint8_t>(s.size()));
  out.insert(out.end(), s.begin(), s.end());
}

std::vector<std::uint8_t> serializeEntry(const PatchMetadata &metadata) {
  if (metadata.dependencies.size() > maxDependencies) {
    throw PatchLogError(std::format("patch '{}' has too many dependencies ({}, max {})", metadata.id, metadata.dependencies.size(), maxDependencies));
  }

  std::vector<std::uint8_t> entry;
  entry.resize(4, 0); // next_entry_va
  appendLenString(entry, metadata.id);
  appendLenString(entry, metadata.name);
  appendLenString(entry, metadata.description);
  appendLenString(entry, metadata.version);
  entry.push_back(static_cast<std::uint8_t>(metadata.dependencies.size()));
  for (const std::string &dep : metadata.dependencies) appendLenString(entry, dep);
  return entry;
}

} // namespace

PatchLog::PatchLog(FirmwareImage &image, std::uint32_t headerVa) : image_(&image), headerVa_(headerVa) {}

std::optional<PatchLog> PatchLog::find(FirmwareImage &image) {
  std::vector<std::uint32_t> hits = findBytes(image, std::span(magic, 4));
  for (std::uint32_t va : hits) {
    if (!image.contains(va, headerSize)) continue;

    std::uint16_t fileFormatVersion = image.readU16(va + 4);
    if (fileFormatVersion != formatVersion) continue;

    return PatchLog(image, va);
  }
  return std::nullopt;
}

PatchLog PatchLog::ensure(FirmwareImage &image, std::uint32_t minFreeBytes) {
  std::uint32_t headerVa;

  if (auto existing = find(image)) {
    headerVa = existing->headerVa_;
  } else {
    std::vector<FreeSpaceRun> createRuns = findFreeSpace(image, headerSize + minFreeBytes);
    if (createRuns.empty()) {
      throw PatchLogError(std::format("no free-space run of at least {} bytes found to create the applied-patch log in", headerSize + minFreeBytes));
    }
    headerVa = createRuns[0].va;

    image.writeBytes(headerVa, std::span(magic, 4));
    image.writeU16(headerVa + 4, formatVersion);
    image.writeU16(headerVa + 6, 0);  // entry_count
    image.writeU32(headerVa + 8, 0);  // first_entry_va
    image.writeU32(headerVa + 12, 0); // last_entry_va
    image.reserve(headerVa, headerSize);
  }

  std::vector<FreeSpaceRun> appendRuns = findFreeSpace(image, minFreeBytes);
  if (appendRuns.empty()) {
    throw PatchLogError(std::format("no free-space run of at least {} bytes found to append a new entry to the applied-patch log", minFreeBytes));
  }
  image.setFreeSpaceRange(appendRuns[0].va, appendRuns[0].va + appendRuns[0].length);

  return PatchLog(image, headerVa);
}

std::uint32_t PatchLog::entrySize(const PatchMetadata &metadata) { return static_cast<std::uint32_t>(serializeEntry(metadata).size()); }

void PatchLog::append(const PatchMetadata &metadata) {
  std::vector<std::uint8_t> entry = serializeEntry(metadata);

  std::uint32_t entryVa = image_->allocate(entry.size(), 4);
  image_->writeBytes(entryVa, entry);

  std::uint16_t count = image_->readU16(headerVa_ + 6);
  std::uint32_t lastEntryVa = image_->readU32(headerVa_ + 12);
  if (lastEntryVa != 0) {
    image_->writeU32(lastEntryVa, entryVa);
  } else {
    image_->writeU32(headerVa_ + 8, entryVa);
  }
  image_->writeU32(headerVa_ + 12, entryVa);
  image_->writeU16(headerVa_ + 6, static_cast<std::uint16_t>(count + 1));
}

bool PatchLog::contains(std::string_view id) const {
  std::uint32_t entryVa = image_->readU32(headerVa_ + 8);
  while (entryVa != 0) {
    std::uint32_t nextVa = image_->readU32(entryVa);
    std::uint8_t idLen = image_->readU8(entryVa + 4);
    std::vector<std::uint8_t> idBytes = image_->readBytes(entryVa + 5, idLen);
    std::string_view entryId(reinterpret_cast<const char *>(idBytes.data()), idBytes.size());
    if (entryId == id) return true;
    entryVa = nextVa;
  }
  return false;
}

} // namespace anxiety
