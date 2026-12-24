#include "anxiety/pattern.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace anxiety {

BytePattern parseBytePattern(const std::string &text) {
  BytePattern pattern;
  std::size_t i = 0;
  while (i < text.size()) {
    if (std::isspace(static_cast<unsigned char>(text[i]))) {
      ++i;
      continue;
    }
    if (text[i] == '?') {
      pattern.push_back(std::nullopt);
      ++i;
      if (i < text.size() && text[i] == '?') ++i;
      continue;
    }
    if (i + 1 >= text.size() || !std::isxdigit(static_cast<unsigned char>(text[i])) || !std::isxdigit(static_cast<unsigned char>(text[i + 1]))) {
      throw std::runtime_error("invalid byte pattern: expected two hex digits or '?' at position " + std::to_string(i));
    }
    pattern.push_back(static_cast<std::uint8_t>(std::stoul(text.substr(i, 2), nullptr, 16)));
    i += 2;
  }
  if (pattern.empty()) throw std::runtime_error("byte pattern is empty");
  return pattern;
}

std::vector<std::uint32_t> findPattern(const FirmwareImage &image, const BytePattern &pattern) {
  std::vector<std::uint32_t> hits;
  const auto &bytes = image.bytes();
  if (pattern.empty() || bytes.size() < pattern.size()) return hits;

  for (std::size_t offset = image.headerSize(); offset + pattern.size() <= bytes.size(); ++offset) {
    bool matched = true;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
      if (pattern[i].has_value() && *pattern[i] != bytes[offset + i]) {
        matched = false;
        break;
      }
    }
    if (matched) hits.push_back(image.offsetToVa(offset));
  }
  return hits;
}

std::vector<std::uint32_t> findBytes(const FirmwareImage &image, std::span<const std::uint8_t> needle) {
  std::vector<std::uint32_t> hits;
  const auto &bytes = image.bytes();
  if (needle.empty() || bytes.size() < needle.size()) return hits;

  for (std::size_t offset = image.headerSize(); offset + needle.size() <= bytes.size(); ++offset) {
    if (std::equal(needle.begin(), needle.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset))) {
      hits.push_back(image.offsetToVa(offset));
    }
  }
  return hits;
}

std::vector<FreeSpaceRun> findFreeSpace(const FirmwareImage &image, std::uint32_t minLength) {
  std::vector<FreeSpaceRun> runs;
  const auto &bytes = image.bytes();
  std::size_t offset = image.headerSize();
  while (offset < bytes.size()) {
    std::uint8_t fill = bytes[offset];
    if ((fill != 0x00 && fill != 0xFF) || image.isReserved(image.offsetToVa(offset))) {
      ++offset;
      continue;
    }
    std::size_t start = offset;
    while (offset < bytes.size() && bytes[offset] == fill && !image.isReserved(image.offsetToVa(offset))) ++offset;
    std::size_t length = offset - start;
    if (length >= minLength) {
      runs.push_back({image.offsetToVa(start), static_cast<std::uint32_t>(length)});
    }
  }
  std::sort(runs.begin(), runs.end(), [](const FreeSpaceRun &a, const FreeSpaceRun &b) { return a.length > b.length; });
  return runs;
}

std::vector<FreeSpaceRun> findFreeRam(const FirmwareImage &image, std::uint32_t regionStart, std::uint32_t regionEnd, std::uint32_t minLength, std::uint32_t marginBytes) {
  if (regionEnd <= regionStart) throw std::runtime_error("findFreeRam: region is empty or inverted");

  std::vector<std::uint32_t> used;
  const auto &bytes = image.bytes();
  for (std::size_t offset = 0; offset + 4 <= bytes.size(); offset += 4) {
    std::uint32_t value = static_cast<std::uint32_t>(bytes[offset]) | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
                          (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
    if (value >= regionStart && value < regionEnd) used.push_back(value);
  }
  for (std::uint32_t va = regionStart; va < regionEnd; va += 4) {
    if (image.isReserved(va)) used.push_back(va);
  }
  std::sort(used.begin(), used.end());
  used.erase(std::unique(used.begin(), used.end()), used.end());

  std::vector<FreeSpaceRun> runs;
  auto considerGap = [&](std::uint32_t gapStart, std::uint32_t gapEnd) {
    std::uint64_t marginedStart = static_cast<std::uint64_t>(gapStart) + marginBytes;
    std::uint64_t marginedEnd = gapEnd >= marginBytes ? static_cast<std::uint64_t>(gapEnd) - marginBytes : 0;
    if (marginedEnd <= marginedStart) return;
    auto length = static_cast<std::uint32_t>(marginedEnd - marginedStart);
    if (length >= minLength) runs.push_back({static_cast<std::uint32_t>(marginedStart), length});
  };

  std::uint32_t cursor = regionStart;
  for (std::uint32_t u : used) {
    if (u > cursor) considerGap(cursor, u);
    cursor = std::max(cursor, u + 4);
  }
  if (regionEnd > cursor) considerGap(cursor, regionEnd);

  std::sort(runs.begin(), runs.end(), [](const FreeSpaceRun &a, const FreeSpaceRun &b) { return a.length > b.length; });
  return runs;
}

} // namespace anxiety
